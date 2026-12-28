/*
    SuperCollider real time audio synthesis system
    Copyright (c) 2002 James McCartney. All rights reserved.
    http://www.audiosynth.com

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301  USA
*/

#ifdef __APPLE__
#    include "../../common/SC_Apple.hpp"
#endif

#include <boost/algorithm/string.hpp>

#include "SC_World.h"
#include "SC_WorldOptions.h"
#include "SC_HiddenWorld.h"
#include "SC_InterfaceTable.h"
#include "SC_AllocPool.h"
#include "SC_GraphDef.h"
#include "SC_UnitDef.h"
#include "SC_BufGen.h"
#include "SC_Node.h"
#include "SC_CoreAudio.h"
#include "SC_Group.h"
#include "SC_Errors.h"
#include "SC_Prototypes.h"
#include "SC_Filesystem.hpp"
#include "SC_Lock.h"
#include "SC_Lib_Cintf.h"
#include "../../common/SC_SndFileHelpers.hpp"
#include "../../common/Samp.hpp"
#include "SC_fftlib.hpp"
#include "SC_Version.hpp"

#ifndef NO_NETWORKING
#    include "SC_ComPort.h"
#endif

#include <cstdio>
#include <vector>

#ifdef _WIN32
#    include <direct.h>
#else
#    include <sys/param.h>
#    include <unistd.h> // for _POSIX_MEMLOCK
#endif

#include "malloc_aligned.hpp"

#include <boost/predef/hardware.h>

#if BOOST_HW_SIMD_X86 >= BOOST_HW_SIMD_X86_SSE_VERSION
#    include <xmmintrin.h>
#endif

// undefine the shadowed scfft functions
#undef scfft_create
#undef scfft_dofft
#undef scfft_doifft
#undef scfft_destroy

#if (_POSIX_MEMLOCK - 0) >= 200112L
#    include <sys/resource.h>
#    include <sys/mman.h>
#endif

#include "server_shm.hpp"

#include <filesystem>

namespace fs = std::filesystem;

InterfaceTable gInterfaceTable;
PrintFunc gPrint = nullptr;

extern HashTable<struct UnitDef, Malloc>* gUnitDefLib;
extern HashTable<struct BufGen, Malloc>* gBufGenLib;
extern HashTable<PlugInCmd, Malloc>* gPlugInCmds;

#ifdef NO_LIBSNDFILE
typedef struct SF_INFO SF_INFO;
#endif

SCBool SendMsgToEngine(World* inWorld, FifoMsg* inMsg);
SCBool SendMsgFromEngine(World* inWorld, FifoMsg* inMsg);

////////////////////////////////////////////////////////////////////////////////

inline void* sc_malloc(size_t size) { return nova::malloc_aligned(size); }

void* sc_dbg_malloc(size_t size, const char* tag, int line) {
    void* ptr = sc_malloc(size);
    fprintf(stderr, "sc_dbg_malloc [%s:%d] %p %zu\n", tag, line, ptr, size);
#if SC_MEMORY_ALIGNMENT > 1
    if (((intptr_t)ptr % SC_MEMORY_ALIGNMENT) != 0) {
        fprintf(stderr, "sc_dbg_malloc [%s:%d] %p %zu: memory alignment error\n", tag, line, ptr, size);
        abort();
    }
#endif
    return ptr;
}

inline void sc_free(void* ptr) { return nova::free_aligned(ptr); }

void sc_dbg_free(void* ptr, const char* tag, int line) {
    fprintf(stderr, "sc_dbg_free [%s:%d]: %p\n", tag, line, ptr);
    sc_free(ptr);
}

inline void* sc_zalloc(size_t n, size_t size) {
    size *= n;
    if (size) {
        void* ptr = sc_malloc(size);
        if (ptr) {
            memset(ptr, 0, size);
            return ptr;
        }
    }
    return nullptr;
}

void* sc_dbg_zalloc(size_t n, size_t size, const char* tag, int line) {
    void* ptr = sc_zalloc(n, size);
    fprintf(stderr, "sc_dbg_zalloc [%s:%d]: %p %zu %zu\n", tag, line, ptr, n, size);
    return ptr;
}

#if SC_DEBUG_MEMORY
#    define malloc_alig(size) sc_dbg_malloc((size), __FUNCTION__, __LINE__)
#    define free_alig(ptr) sc_dbg_free((ptr), __FUNCTION__, __LINE__)
#    define zalloc_(n, size) sc_dbg_zalloc((n), (size), __FUNCTION__, __LINE__)
#else
#    define malloc_alig(size) sc_malloc((size))
#    define free_alig(ptr) sc_free((ptr))
#    define zalloc_(n, size) sc_zalloc((n), (size))
#endif // SC_DEBUG_MEMORY

void* zalloc(size_t n, size_t size) { return zalloc_(n, size); }

void zfree(void* ptr) { return free_alig(ptr); }


////////////////////////////////////////////////////////////////////////////////

// Set denormal FTZ mode on CPUs that need/support it.
void sc_SetDenormalFlags() {
#if BOOST_HW_SIMD_X86 >= BOOST_HW_SIMD_X86_SSE_VERSION
    _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON);
    _mm_setcsr(_mm_getcsr() | 0x40); // DAZ
#elif defined(__VFP_FP__)
    // the Cortex A8, along with the SIMD Neon unit.
    // This function turns on "fast mode" by enabling
    // flushing denormals to zero on the VFP.
    // The NEON already flushe to zero, so it requires
    // no specific settings.
    /* This code is from math-neon/math_runfast.c
    Copyright (c) 2015 Lachlan Tychsen-Smith (lachlan.ts@gmail.com)
    MIT License
     */
    static const unsigned int x = 0x04086060;
    static const unsigned int y = 0x03000000;
    int r;
    asm volatile("fmrx	%0, fpscr			\n\t" // r0 = FPSCR
                 "and	%0, %0, %1			\n\t" // r0 = r0 & 0x04086060
                 "orr	%0, %0, %2			\n\t" // r0 = r0 | 0x03000000
                 "fmxr	fpscr, %0			\n\t" // FPSCR = r0
                 : "=r"(r)
                 : "r"(x), "r"(y));
#endif
}

////////////////////////////////////////////////////////////////////////////////

SCBool BufGen_Create(const char* inName, BufGenFunc inFunc);

static SCBool getScopeBuffer(World* inWorld, int index, int channels, int maxFrames, ScopeBufferHnd* hnd);
static void pushScopeBuffer(World* inWorld, ScopeBufferHnd* hnd, int frames);
static void releaseScopeBuffer(World* inWorld, ScopeBufferHnd* hnd);

// C API version that takes the SF_INFO by pointer
SCErr sndfileFormatInfoFromStrings(SF_INFO* info, const char* headerFormat, const char* sampleFormat) {
    assert(info != nullptr);
#ifdef NO_LIBSNDFILE
    return kSCErr_Failed;
#else
    return sndfileFormatInfoFromStrings(*info, headerFormat, sampleFormat);
#endif
}

void InterfaceTable_Init() {
    InterfaceTable* ft = &gInterfaceTable;

    ft->mStructSize = SC_IMPLEMENTED_STRUCT_SIZE(InterfaceTable, fReleaseScopeBuffer);

    ft->mApiVersion = SC_API_VERSION;

    ft->mSCVersionMajor = SC_VersionMajor;
    ft->mSCVersionMinor = SC_VersionMinor;
    ft->mSCVersionPatch = SC_VersionPatch;

    ft->mSine = gSine;
    ft->mCosecant = gInvSine;
    ft->mSineSize = kSineSize;
    ft->mSineWavetable = gSineWavetable;

    ft->fPrint = &scprintf;

    ft->fRanSeed = &server_timeseed;

    ft->fNodeEnd = &Node_End;

    ft->fDefineUnit = &UnitDef_Create;
    ft->fDefineBufGen = &BufGen_Create;
    ft->fClearUnitOutputs = &Unit_ZeroOutputs;

    ft->fNRTAlloc = &malloc;
    ft->fNRTRealloc = &realloc;
    ft->fNRTFree = &free;

    ft->fRTAlloc = &World_Alloc;
    ft->fRTRealloc = &World_Realloc;
    ft->fRTFree = &World_Free;

    ft->fNodeRun = &Node_SetRun;

    ft->fSendTrigger = &Node_SendTrigger;
    ft->fSendNodeReply = &Node_SendReply;

    ft->fDefineUnitCmd = &UnitDef_AddCmd;
    ft->fDefineUnitCmdEx = &UnitDef_AddCmdEx;
    ft->fDefinePlugInCmd = &PlugIn_DefineCmd;

    ft->fSendMsgFromRT = &SendMsgFromEngine;
    ft->fSendMsgToRT = &SendMsgToEngine;

    ft->fSndFileFormatInfoFromStrings = &sndfileFormatInfoFromStrings;

    ft->fGetNode = &World_GetNode;
    ft->fGetGraph = &World_GetGraph;

    ft->fNRTLock = &World_NRTLock;
    ft->fNRTUnlock = &World_NRTUnlock;

    ft->fGroup_DeleteAll = &Group_DeleteAll;
    ft->fDoneAction = &Unit_DoneAction;
    ft->fDoAsynchronousCommand = &PerformAsynchronousCommand;
    ft->fDoAsynchronousCommandEx = &PerformAsynchronousCommandEx;
    ft->fDoAsyncUnitCommand = &PerformAsyncUnitCommand;
    ft->fBufAlloc = &bufAlloc;

    ft->fSCfftCreate = &scfft_create;
    ft->fSCfftDestroy = &scfft_destroy;
    ft->fSCfftDoFFT = &scfft_dofft;
    ft->fSCfftDoIFFT = &scfft_doifft;

    ft->fGetScopeBuffer = &getScopeBuffer;
    ft->fPushScopeBuffer = &pushScopeBuffer;
    ft->fReleaseScopeBuffer = &releaseScopeBuffer;
}

void initializeScheduler();

static void World_LoadGraphDefs(World* world);
void World_LoadGraphDefs(World* world) {
    GraphDef* list = nullptr;
    using DirName = SC_Filesystem::DirName;

    if (const char* rawSynthDefPath = getenv("SC_SYNTHDEF_PATH"); rawSynthDefPath && rawSynthDefPath[0] != '\0') {
        if (world->mVerbosity > 0)
            scprintf("Loading synthdefs from path: %s\n", rawSynthDefPath);
        std::vector<std::string> synthDefPaths;
        boost::split(synthDefPaths, rawSynthDefPath, boost::is_any_of(kPathListSeparator));
        for (const auto& synthDefPath : synthDefPaths) {
            list = GraphDef_LoadDir(world, synthDefPath, list);
            GraphDef_Define(world, list);
        }
    } else {
        fs::path path = SC_Filesystem::instance().getDirectory(DirName::UserAppSupport) / "synthdefs";
        if (world->mVerbosity > 0)
            scprintf("Loading synthdefs from default path: %s\n", SC_Codecvt::path_to_utf8_str(path).c_str());
        list = GraphDef_LoadDir(world, path, list);
        GraphDef_Define(world, list);
    }
}

#ifndef NO_NETWORKING
namespace scsynth {
void startAsioThread();
void stopAsioThread();
bool asioThreadStarted();
void postAsioThread(std::function<void()> task);
}
#endif

World* World_New(WorldOptions* inOptions) {
#if (_POSIX_MEMLOCK - 0) >= 200112L
    if (inOptions->mMemoryLocking && inOptions->mRealTime) {
        bool lock_memory = false;

        rlimit limit;

        int failure = getrlimit(RLIMIT_MEMLOCK, &limit);
        if (failure)
            scprintf("getrlimit failure\n");
        else {
            if (limit.rlim_cur == RLIM_INFINITY and limit.rlim_max == RLIM_INFINITY)
                lock_memory = true;
            else
                scprintf("memory locking disabled due to resource limiting\n");

            if (lock_memory) {
                if (mlockall(MCL_FUTURE) != -1)
                    scprintf("memory locking enabled.\n");
            }
        }
    }
#endif

    World* world = nullptr;

    try {
        // thread-safe one-time initialization
        static bool initialized = [&]() {
            InterfaceTable_Init();
            initializeLibrary(inOptions->mUGensPluginPath, inOptions->mExcludeExtensionDirs);
            initializeScheduler();
            return true;
        }();

        world = (World*)zalloc(1, sizeof(World));

#ifdef SC_BELA
        world->mStructSize = SC_IMPLEMENTED_STRUCT_SIZE(World, mBelaMaxScopeChannels);
#else
        world->mStructSize = SC_IMPLEMENTED_STRUCT_SIZE(World, mRestrictedPath);
#endif

        world->hw = (HiddenWorld*)zalloc(1, sizeof(HiddenWorld));

        HiddenWorld* hw = world->hw;
        hw->mAllocPool = new AllocPool(malloc, free, inOptions->mRealTimeMemorySize * 1024, 0);
        hw->mQuitProgram = new boost::sync::semaphore(0);
        hw->mTerminating = false;
        hw->mGraphDefLib = new HashTable<struct GraphDef, Malloc>(&gMalloc, inOptions->mMaxGraphDefs, false);
        hw->mNodeLib = new IntHashTable<Node, AllocPool>(hw->mAllocPool, inOptions->mMaxNodes, false);
        hw->mUsers = new Clients();
        hw->mMaxUsers = inOptions->mMaxLogins;
        hw->mAvailableClientIDs = new ClientIDs();
        for (int i = 0; i < hw->mMaxUsers; i++) {
            hw->mAvailableClientIDs->push_back(i);
        }
        hw->mClientIDdict = new ClientIDDict();
        hw->mHiddenID = -8;
        hw->mRecentID = -8;

        world->mNumUnits = 0;
        world->mNumGraphs = 0;
        world->mNumGroups = 0;

        world->mBufCounter = 0;
        world->mBufLength = inOptions->mBufLength;
        world->mSampleOffset = 0;
        world->mSubsampleOffset = 0.f;
        world->mNumAudioBusChannels = inOptions->mNumAudioBusChannels;
        world->mNumControlBusChannels = inOptions->mNumControlBusChannels;
        world->mNumInputs = inOptions->mNumInputBusChannels;
        world->mNumOutputs = inOptions->mNumOutputBusChannels;

        world->mVerbosity = inOptions->mVerbosity;
        world->mErrorNotification = 1; // i.e., 0x01 | 0x02
        world->mLocalErrorNotification = 0;

        if (inOptions->mSharedMemoryID) {
            server_shared_memory_creator::cleanup(inOptions->mSharedMemoryID);
            hw->mShmem =
                new server_shared_memory_creator(inOptions->mSharedMemoryID, inOptions->mNumControlBusChannels);
            world->mControlBus = hw->mShmem->get_control_busses();
        } else {
            hw->mShmem = nullptr;
            world->mControlBus = (float*)zalloc(world->mNumControlBusChannels, sizeof(float));
        }

        world->mNumSharedControls = 0;
        world->mSharedControls = inOptions->mSharedControls;

        int numsamples = world->mBufLength * world->mNumAudioBusChannels;
        world->mAudioBus = (float*)zalloc(numsamples, sizeof(float));

        world->mAudioBusTouched = (int32*)zalloc(inOptions->mNumAudioBusChannels, sizeof(int32));
        world->mControlBusTouched = (int32*)zalloc(inOptions->mNumControlBusChannels, sizeof(int32));

        world->mNumSndBufs = inOptions->mNumBuffers;
        world->mSndBufs = (SndBuf*)zalloc(world->mNumSndBufs, sizeof(SndBuf));
        world->mSndBufsNonRealTimeMirror = (SndBuf*)zalloc(world->mNumSndBufs, sizeof(SndBuf));
        world->mSndBufUpdates = (SndBufUpdates*)zalloc(world->mNumSndBufs, sizeof(SndBufUpdates));
        const auto sndBufSize = SC_IMPLEMENTED_STRUCT_SIZE(SndBuf, sndfile);
        for (int i = 0; i < world->mNumSndBufs; ++i) {
            world->mSndBufs[i].mStructSize = sndBufSize;
            world->mSndBufsNonRealTimeMirror[i].mStructSize = sndBufSize;
        }

        GroupNodeDef_Init();

        int err = Group_New(world, 0, &world->mTopGroup);
        if (err)
            throw err;

        world->mRealTime = inOptions->mRealTime;

        world->ft = &gInterfaceTable;

        world->mNumRGens = inOptions->mNumRGens;
        world->mRGen = new RGen[world->mNumRGens];
        for (uint32 i = 0; i < world->mNumRGens; ++i) {
            world->mRGen[i].init(server_timeseed());
        }

        world->mNRTLock = new SC_Lock();
        world->mDriverLock = new SC_Lock();

        if (inOptions->mPassword) {
            strncpy(world->hw->mPassword, inOptions->mPassword, 31);
            world->hw->mPassword[31] = 0;
        } else {
            world->hw->mPassword[0] = 0;
        }
#ifdef SC_BELA
        world->hw->mBelaAnalogInputChannels = inOptions->mBelaAnalogInputChannels;
        world->hw->mBelaAnalogOutputChannels = inOptions->mBelaAnalogOutputChannels;
        world->hw->mBelaDigitalChannels = inOptions->mBelaDigitalChannels;
        world->hw->mBelaHeadphoneLevel = inOptions->mBelaHeadphoneLevel;
        world->hw->mBelaPgaGainLeft = inOptions->mBelaPgaGainLeft;
        world->hw->mBelaPgaGainRight = inOptions->mBelaPgaGainRight;
        world->hw->mBelaSpeakerMuted = inOptions->mBelaSpeakerMuted;
        world->hw->mBelaDacLevel = inOptions->mBelaDacLevel;
        world->hw->mBelaAdcLevel = inOptions->mBelaAdcLevel;
        world->hw->mBelaNumMuxChannels = inOptions->mBelaNumMuxChannels;
        world->hw->mBelaPru = inOptions->mBelaPru;
        world->mBelaMaxScopeChannels = inOptions->mBelaMaxScopeChannels;
#endif // SC_BELA

#ifdef __APPLE__
        world->hw->mInputStreamsEnabled = inOptions->mInputStreamsEnabled;
        world->hw->mOutputStreamsEnabled = inOptions->mOutputStreamsEnabled;
#endif
        world->hw->mInDeviceName = inOptions->mInDeviceName;
        world->hw->mOutDeviceName = inOptions->mOutDeviceName;
        hw->mMaxWireBufs = inOptions->mMaxWireBufs;
        hw->mWireBufSpace = nullptr;

        world->mRendezvous = inOptions->mRendezvous;

        world->mRestrictedPath = inOptions->mRestrictedPath;

        sc_SetDenormalFlags();

        if (world->mRealTime) {
            hw->mAudioDriver = SC_NewAudioDriver(world);
            hw->mAudioDriver->SetPreferredHardwareBufferFrameSize(inOptions->mPreferredHardwareBufferFrameSize);
            hw->mAudioDriver->SetPreferredSampleRate(inOptions->mPreferredSampleRate);
#ifdef __APPLE__
            hw->mAudioDriver->SetSafetyClipThreshold(inOptions->mSafetyClipThreshold);
#endif

            if (inOptions->mLoadGraphDefs) {
                World_LoadGraphDefs(world);
            }

            if (!hw->mAudioDriver->Setup()) {
                scprintf("could not initialize audio.\n");
                return nullptr;
            }
            if (!hw->mAudioDriver->Start()) {
                scprintf("start audio failed.\n");
                return nullptr;
            }

#ifdef __APPLE__
            SC::Apple::disableAppNap();
#endif
        } else {
            hw->mAudioDriver = nullptr;
        }

#ifndef NO_NETWORKING
        if (!scsynth::asioThreadStarted()) {
            scsynth::startAsioThread();
        }
#endif

    } catch (std::exception& exc) {
        scprintf("Exception in World_New: %s\n", exc.what());
        World_Cleanup(world, true);
        return nullptr;
    } catch (...) {}
    return world;
}

int World_CopySndBuf(World* world, uint32 index, SndBuf* outBuf, bool onlyIfChanged, bool* outDidChange) {
    if (index > world->mNumSndBufs)
        return kSCErr_IndexOutOfRange;

    SndBufUpdates* updates = world->mSndBufUpdates + index;
    bool didChange = updates->reads != updates->writes;

    if (!onlyIfChanged || didChange) {
        reinterpret_cast<SC_Lock*>(world->mNRTLock)->lock();

        SndBuf* buf = world->mSndBufsNonRealTimeMirror + index;

        if (buf->data && buf->samples) {
            uint32 bufSize = buf->samples * sizeof(float);
            if (buf->samples != outBuf->samples) {
                free_alig(outBuf->data);
                outBuf->data = (float*)malloc_alig(bufSize);
            }
            memcpy(outBuf->data, buf->data, bufSize);
            outBuf->channels = buf->channels;
            outBuf->samples = buf->samples;
            outBuf->frames = buf->frames;
            outBuf->mask = buf->mask;
            outBuf->mask1 = buf->mask1;
        } else {
            free_alig(outBuf->data);
            outBuf->data = nullptr;
            outBuf->channels = 0;
            outBuf->samples = 0;
            outBuf->frames = 0;
            outBuf->mask = 0;
            outBuf->mask1 = 0;
        }

        outBuf->samplerate = buf->samplerate;
        outBuf->sampledur = buf->sampledur;
        outBuf->coord = buf->coord;
        outBuf->sndfile = nullptr;

        updates->reads = updates->writes;

        reinterpret_cast<SC_Lock*>(world->mNRTLock)->unlock();
    }

    if (outDidChange)
        *outDidChange = didChange;

    return kSCErr_None;
}

bool nextOSCPacket(FILE* file, std::vector<char>& buffer, OSC_Packet& packet, int64& outTime) {
    int32 msglen;
    if (fread(&msglen, 1, sizeof(int32), file) != sizeof(int32))
        return false;

    // msglen is in network byte order
    msglen = OSCint((char*)&msglen);
    if (msglen < 0) {
        std::stringstream ss;
        ss << "nextOSCPacket: bad message size (" << msglen << ")\n";
        throw std::runtime_error(ss.str());
    }

    // grow buffer on demand
    if (msglen > buffer.size()) {
        buffer.resize(msglen);
    }

    size_t read = fread(buffer.data(), 1, msglen, file);
    if (read != msglen)
        throw std::runtime_error("nextOSCPacket: invalid read of OSC packet\n");

    packet.mData = buffer.data();
    packet.mSize = msglen;

    if (strcmp(packet.mData, "#bundle") != 0)
        throw std::runtime_error("OSC packet not a bundle\n");

    outTime = OSCtime(packet.mData + 8);

    return true;
}

void PerformOSCBundle(World* inWorld, const OSC_Packet& inPacket);

#ifndef NO_LIBSNDFILE
void World_NonRealTimeSynthesis(World* world, WorldOptions* inOptions) {
    if (inOptions->mLoadGraphDefs) {
        World_LoadGraphDefs(world);
    }
    int bufLength = world->mBufLength;
    int fileBufFrames = inOptions->mPreferredHardwareBufferFrameSize;
    if (fileBufFrames <= 0)
        fileBufFrames = 8192;
    // round fileBufFrames to multiple of bufLength
    int bufMultiple = (fileBufFrames + bufLength - 1) / bufLength;
    fileBufFrames = bufMultiple * bufLength;

    // batch process non real time audio
    if (!inOptions->mNonRealTimeOutputFilename)
        throw std::runtime_error("Non-real-time output filename is NULL.\n");

    int numOutputChannels = world->mNumOutputs;
    std::vector<float> outputFileBuf;
    outputFileBuf.resize(numOutputChannels * fileBufFrames);
    {
        SF_INFO outputFileInfo {};
        outputFileInfo.channels = numOutputChannels;
        outputFileInfo.samplerate = inOptions->mPreferredSampleRate;
        auto err = sndfileFormatInfoFromStrings(outputFileInfo, inOptions->mNonRealTimeOutputHeaderFormat,
                                                inOptions->mNonRealTimeOutputSampleFormat);
        if (err != kSCErr_None) {
            throw std::runtime_error("Bad header or sample format\n");
        }

        const char* fileName = inOptions->mNonRealTimeOutputFilename;
        world->hw->mNRTOutputFile = sndfileOpenFromCStr(fileName, SFM_WRITE, &outputFileInfo);
        if (!world->hw->mNRTOutputFile) {
            std::stringstream ss;
            ss << "Couldn't open non-real-time output file '" << fileName << "': " << sf_strerror(nullptr) << "\n";
            throw std::runtime_error(ss.str());
        }

        sf_command(world->hw->mNRTOutputFile, SFC_SET_CLIPPING, nullptr, SF_TRUE);
    }

    int numInputChannels = 0;
    std::vector<float> inputFileBuf;
    if (inOptions->mNonRealTimeInputFilename) {
        SF_INFO inputFileInfo {};
        const char* fileName = inOptions->mNonRealTimeInputFilename;
        world->hw->mNRTInputFile = sndfileOpenFromCStr(fileName, SFM_READ, &inputFileInfo);
        if (!world->hw->mNRTInputFile) {
            std::stringstream ss;
            ss << "Couldn't open non-real-time input file '" << fileName << "': " << sf_strerror(nullptr) << "\n";
            throw std::runtime_error(ss.str());
        }

        numInputChannels = inputFileInfo.channels;
        if (numInputChannels != world->mNumInputs)
            scprintf("WARNING: input file channels didn't match number of inputs specified in options.\n");
        // Keep the number of input bus channels!
        // Otherwise clients would operate with a wrong private audio bus offset!

        inputFileBuf.resize(numInputChannels * fileBufFrames);

        if (inputFileInfo.samplerate != (int)inOptions->mPreferredSampleRate)
            scprintf("WARNING: input file sample rate does not equal output sample rate.\n");
    } else {
        world->hw->mNRTInputFile = nullptr;
    }

    FILE* cmdFile;
    if (auto fileName = inOptions->mNonRealTimeCmdFilename) {
#    ifdef _WIN32
        cmdFile = fopen(inOptions->mNonRealTimeCmdFilename, "rb");
#    else
        cmdFile = fopen(inOptions->mNonRealTimeCmdFilename, "r");
#    endif
        if (!cmdFile) {
            std::stringstream ss;
            ss << "Couldn't open non-real-time command file '" << cmdFile << "'\n";
            throw std::runtime_error(ss.str());
        }
    } else
        cmdFile = stdin;

    std::vector<char> buffer;
    buffer.reserve(8192);

    OSC_Packet packet {};
    packet.mIsBundle = true;
    packet.mReplyAddr.mReplyFunc = null_reply_func;

    int64 schedTime = 0;

    if (!nextOSCPacket(cmdFile, buffer, packet, schedTime))
        throw std::runtime_error("command file empty.\n");

    int64 prevTime = schedTime;

    World_SetSampleRate(world, inOptions->mPreferredSampleRate);
    World_Start(world);

    int64 oscTime = 0;
    const double oscToSeconds = 1.0 / pow(2.0, 32.0);
    const double oscToSamples = inOptions->mPreferredSampleRate * oscToSeconds;
    const double samplesToOSC = std::pow(2.0, 32.0) / inOptions->mPreferredSampleRate;

    if (inOptions->mVerbosity >= 0) {
        printf("start time %g\n", schedTime * oscToSeconds);
    }

    bool run = true;
    int inBufStep = numInputChannels * bufLength;
    int outBufStep = numOutputChannels * bufLength;
    float* inputBuses = world->mAudioBus + world->mNumOutputs * bufLength;
    const float* outputBuses = world->mAudioBus;
    int32* inputTouched = world->mAudioBusTouched + world->mNumOutputs;
    const int32* outputTouched = world->mAudioBusTouched;

    while (run) {
        sf_count_t bufFramesCalculated = 0;
        float* inBufPos = inputFileBuf.data();
        float* outBufPos = outputFileBuf.data();

        if (world->hw->mNRTInputFile) {
            int framesRead = sf_readf_float(world->hw->mNRTInputFile, inputFileBuf.data(), fileBufFrames);
            if (framesRead < fileBufFrames) {
                std::fill_n(inputFileBuf.data() + framesRead * numInputChannels,
                            (fileBufFrames - framesRead) * numInputChannels, 0);
            }
        }

        for (int i = 0; i < bufMultiple && run; ++i) {
            const int bufCounter = world->mBufCounter;

            // deinterleave input buffer to input buses
            // NOTE: the number of input buses does not have to match the number of input channels!
            // Extra input channels are ignored, missing input channels are replaced with silence.
            float* inBus = inputBuses;
            for (int j = 0; j < world->mNumInputs; ++j, inBus += bufLength) {
                if (j < numInputChannels) {
                    const float* inFileBufPtr = inBufPos + j;
                    for (int k = 0; k < bufLength; ++k) {
                        inBus[k] = *inFileBufPtr;
                        inFileBufPtr += numInputChannels;
                    }
                } else {
                    std::fill_n(inBus, bufLength, 0.f);
                }
                inputTouched[j] = bufCounter;
            }

            // execute ready commands.
            // NOTE: instead of incrementing the OSC time every tick, we calculate it from the
            // buffer counter to avoid cumulative errors.
            const int64 nextTime = static_cast<int64>((bufCounter + 1) * bufLength * samplesToOSC);

            while (schedTime <= nextTime) {
                const float diffTime = (float)(schedTime - oscTime) * oscToSamples + 0.5;
                const float diffTimeFloor = floor(diffTime);
                world->mSampleOffset = (int)diffTimeFloor;
                world->mSubsampleOffset = diffTime - diffTimeFloor;

                if (world->mSampleOffset < 0)
                    world->mSampleOffset = 0;
                else if (world->mSampleOffset >= bufLength)
                    world->mSampleOffset = bufLength - 1;

                PerformOSCBundle(world, packet);
                if (!nextOSCPacket(cmdFile, buffer, packet, schedTime)) {
                    run = false;
                    break;
                }

                if (inOptions->mVerbosity >= 0) {
                    printf("nextOSCPacket %g\n", schedTime * oscToSeconds);
                }
                if (schedTime < prevTime) {
                    scprintf("ERROR: Packet time stamps out-of-order.\n");
                    run = false;
                    goto Bail;
                }
                prevTime = schedTime;
            }

            World_Run(world);

            // interleave output buses to output buffer
            const float* outBus = outputBuses;
            for (int j = 0; j < numOutputChannels; ++j, outBus += bufLength) {
                float* outFileBufPtr = outBufPos + j;
                if (outputTouched[j] == bufCounter) {
                    for (int k = 0; k < bufLength; ++k) {
                        *outFileBufPtr = outBus[k];
                        outFileBufPtr += numOutputChannels;
                    }
                } else {
                    for (int k = 0; k < bufLength; ++k) {
                        *outFileBufPtr = 0.f;
                        outFileBufPtr += numOutputChannels;
                    }
                }
            }

            bufFramesCalculated += bufLength;
            inBufPos += inBufStep;
            outBufPos += outBufStep;
            world->mBufCounter++;
            oscTime = nextTime;
        }

    Bail:
        // write output
        sf_writef_float(world->hw->mNRTOutputFile, outputFileBuf.data(), bufFramesCalculated);
    }

    if (cmdFile != stdin)
        fclose(cmdFile);
    sf_close(world->hw->mNRTOutputFile);
    world->hw->mNRTOutputFile = nullptr;

    if (world->hw->mNRTInputFile) {
        sf_close(world->hw->mNRTInputFile);
        world->hw->mNRTInputFile = nullptr;
    }

    World_Cleanup(world, true);
}
#endif // !NO_LIBSNDFILE

void World_WaitForQuit(World* inWorld, bool unloadPlugins) {
    try {
        inWorld->hw->mQuitProgram->wait();
        World_Cleanup(inWorld, unloadPlugins);
    } catch (std::exception& exc) { scprintf("Exception in World_WaitForQuit: %s\n", exc.what()); } catch (...) {
    }
}

void World_SetSampleRate(World* inWorld, double inSampleRate) {
    inWorld->mSampleRate = inSampleRate;
    Rate_Init(&inWorld->mFullRate, inSampleRate, inWorld->mBufLength);
    Rate_Init(&inWorld->mBufRate, inSampleRate / inWorld->mBufLength, 1);
}

////////////////////////////////////////////////////////////////////////////////

void* World_Alloc(World* inWorld, size_t inByteSize) { return inWorld->hw->mAllocPool->Alloc(inByteSize); }

void* World_Realloc(World* inWorld, void* inPtr, size_t inByteSize) {
    return inWorld->hw->mAllocPool->Realloc(inPtr, inByteSize);
}

size_t World_TotalFree(World* inWorld) { return inWorld->hw->mAllocPool->TotalFree(); }

size_t World_LargestFreeChunk(World* inWorld) { return inWorld->hw->mAllocPool->LargestFreeChunk(); }

void World_Free(World* inWorld, void* inPtr) { inWorld->hw->mAllocPool->Free(inPtr); }

////////////////////////////////////////////////////////////////////////////////

int32* GetKey(GraphDef* inGraphDef) { return inGraphDef->mNodeDef.mName; }

int32 GetHash(GraphDef* inGraphDef) { return inGraphDef->mNodeDef.mHash; }

void World_AddGraphDef(World* inWorld, GraphDef* inGraphDef) {
    bool added = inWorld->hw->mGraphDefLib->Add(inGraphDef);
    if (!added)
        scprintf(
            "ERROR: Could not add SynthDef %s.\nTry adjusting ServerOptions:maxSynthDefs or the -d cmdline flag.\n",
            (char*)inGraphDef->mNodeDef.mName);
    for (uint32 i = 0; i < inGraphDef->mNumVariants; ++i) {
        GraphDef* var = inGraphDef->mVariants + i;
        added = inWorld->hw->mGraphDefLib->Add(var);
        if (!added)
            scprintf(
                "ERROR: Could not add SynthDef %s.\nTry adjusting ServerOptions:maxSynthDefs or the -d cmdline flag.\n",
                (char*)var->mNodeDef.mName);
    }
}

void World_RemoveGraphDef(World* inWorld, GraphDef* inGraphDef) {
    for (uint32 i = 0; i < inGraphDef->mNumVariants; ++i) {
        GraphDef* var = inGraphDef->mVariants + i;
        inWorld->hw->mGraphDefLib->Remove(var);
    }
    inWorld->hw->mGraphDefLib->Remove(inGraphDef);
}

/** @brief implements the \c /d_freeAll command */
void World_FreeAllGraphDefs(World* inWorld) {
    GrafDefTable* lib = inWorld->hw->mGraphDefLib;
    int size = lib->TableSize();
    GraphDef* defList = nullptr;

    for (int i = 0; i < size; ++i) {
        GraphDef* def = lib->AtIndex(i);
        if (def) {
            if (inWorld->mRealTime) {
                assert(def->mRefCount > 0);
                if (--def->mRefCount == 0) {
                    // add to list
                    assert(def->mNext == nullptr);
                    def->mNext = defList;
                    defList = def;
                }
            } else {
                // release it immediately
                GraphDef_Release(inWorld, def);
            }
        }
    }

    lib->MakeEmpty();

    if (defList) {
        // free all released GraphDefs with a single command
        DeleteGraphDefMsg msg;
        msg.mWorld = inWorld;
        msg.mDefList = defList;
        inWorld->hw->mDeleteGraphDefs.Write(msg);
    }
}

GraphDef* World_GetGraphDef(World* inWorld, int32* inKey) { return inWorld->hw->mGraphDefLib->Get(inKey); }

////////////////////////////////////////////////////////////////////////////////

int32* GetKey(UnitDef* inUnitDef) { return inUnitDef->mUnitDefName; }

int32 GetHash(UnitDef* inUnitDef) { return inUnitDef->mHash; }

bool AddUnitDef(UnitDef* inUnitDef) { return gUnitDefLib->Add(inUnitDef); }

bool RemoveUnitDef(UnitDef* inUnitDef) { return gUnitDefLib->Remove(inUnitDef); }

UnitDef* GetUnitDef(int32* inKey) { return gUnitDefLib->Get(inKey); }

////////////////////////////////////////////////////////////////////////////////

int32* GetKey(BufGen* inBufGen) { return inBufGen->mBufGenName; }

int32 GetHash(BufGen* inBufGen) { return inBufGen->mHash; }

bool AddBufGen(BufGen* inBufGen) { return gBufGenLib->Add(inBufGen); }

bool RemoveBufGen(BufGen* inBufGen) { return gBufGenLib->Remove(inBufGen); }

BufGen* GetBufGen(int32* inKey) { return gBufGenLib->Get(inKey); }

////////////////////////////////////////////////////////////////////////////////

int32* GetKey(PlugInCmd* inPlugInCmd) { return inPlugInCmd->mCmdName; }

int32 GetHash(PlugInCmd* inPlugInCmd) { return inPlugInCmd->mHash; }

bool AddPlugInCmd(PlugInCmd* inPlugInCmd) { return gPlugInCmds->Add(inPlugInCmd); }

bool RemovePlugInCmd(PlugInCmd* inPlugInCmd) { return gPlugInCmds->Remove(inPlugInCmd); }

PlugInCmd* GetPlugInCmd(int32* inKey) { return gPlugInCmds->Get(inKey); }

////////////////////////////////////////////////////////////////////////////////

int32 GetKey(Node* inNode) { return inNode->mID; }

int32 GetHash(Node* inNode) { return inNode->mHash; }

bool World_AddNode(World* inWorld, Node* inNode) { return inWorld->hw->mNodeLib->Add(inNode); }

bool World_RemoveNode(World* inWorld, Node* inNode) { return inWorld->hw->mNodeLib->Remove(inNode); }

Node* World_GetNode(World* inWorld, int32 inID) {
    if (inID == -1)
        inID = inWorld->hw->mRecentID;
    return inWorld->hw->mNodeLib->Get(inID);
}

Graph* World_GetGraph(World* inWorld, int32 inID) {
    if (inID == -1)
        inID = inWorld->hw->mRecentID;
    Node* node = World_GetNode(inWorld, inID);
    if (!node)
        return nullptr;
    return node->mIsGroup ? nullptr : (Graph*)node;
}

Group* World_GetGroup(World* inWorld, int32 inID) {
    Node* node = World_GetNode(inWorld, inID);
    if (!node)
        return nullptr;
    return node->mIsGroup ? (Group*)node : nullptr;
}

////////////////////////////////////////////////////////////////////////////////

void World_Run(World* inWorld) {
    // run top group
    Node* node = (Node*)inWorld->mTopGroup;
    (*node->mCalcFunc)(node);
}

void World_Start(World* inWorld) {
    inWorld->mBufCounter = 0;
    for (uint32 i = 0; i < inWorld->mNumAudioBusChannels; ++i)
        inWorld->mAudioBusTouched[i] = -1;
    for (uint32 i = 0; i < inWorld->mNumControlBusChannels; ++i)
        inWorld->mControlBusTouched[i] = -1;

    inWorld->hw->mWireBufSpace = (float*)malloc_alig(inWorld->hw->mMaxWireBufs * inWorld->mBufLength * sizeof(float));

    inWorld->hw->mTriggers.MakeEmpty();
    inWorld->hw->mNodeMsgs.MakeEmpty();
    inWorld->hw->mNodeEnds.MakeEmpty();
    inWorld->mRunning = true;
}

void World_Quit(World* world) { world->hw->mQuitProgram->post(); }

void World_Cleanup(World* world, bool unloadPlugins) {
    if (!world)
        return;

    HiddenWorld* hw = world->hw;
    assert(hw != nullptr);

    hw->mTerminating = true;

#ifndef NO_NETWORKING
    if (scsynth::asioThreadStarted()) {
        if (world->mRealTime) {
            // We close all open UDP and TCP ports on the ASIO thread and let any pending tasks
            // finish gracefully. Note that we only actually destroy the ports *after* we have
            // joined the ASIO thread because that's when we know there are no more pending tasks.
            scsynth::postAsioThread([hw]() {
                if (hw->mUdpInPort)
                    hw->mUdpInPort->close();
                if (hw->mTcpInPort)
                    hw->mTcpInPort->close();
            });
        }

        // let the ASIO thread finish/cancel all pending tasks and then join it.
        scsynth::stopAsioThread();
    }
#endif

    if (world->mRealTime)
        hw->mAudioDriver->Stop();

    world->mRunning = false;

    if (world->mTopGroup)
        Group_DeleteAll(world->mTopGroup);

    // NOTE: only unload plugins after all Nodes have been destroyed,
    // but before the World is cleaned up!
    deinitializeLibrary(unloadPlugins);

    reinterpret_cast<SC_Lock*>(world->mDriverLock)->lock();
    if (hw) {
        sc_free(hw->mWireBufSpace);
        delete hw->mAudioDriver;
        hw->mAudioDriver = nullptr;
    }
    delete reinterpret_cast<SC_Lock*>(world->mNRTLock);
    reinterpret_cast<SC_Lock*>(world->mDriverLock)->unlock();
    delete reinterpret_cast<SC_Lock*>(world->mDriverLock);
    World_Free(world, world->mTopGroup);

    for (uint32 i = 0; i < world->mNumSndBufs; ++i) {
        SndBuf* nrtbuf = world->mSndBufsNonRealTimeMirror + i;
        SndBuf* rtbuf = world->mSndBufs + i;

        if (nrtbuf->data)
            free_alig(nrtbuf->data);
        if (rtbuf->data && rtbuf->data != nrtbuf->data)
            free_alig(rtbuf->data);

#ifndef NO_LIBSNDFILE
        if (nrtbuf->sndfile)
            sf_close(GETSNDFILE(nrtbuf));
        if (rtbuf->sndfile && rtbuf->sndfile != nrtbuf->sndfile)
            sf_close(GETSNDFILE(rtbuf));
#endif
    }

    free_alig(world->mSndBufsNonRealTimeMirror);
    free_alig(world->mSndBufs);

    free_alig(world->mControlBusTouched);
    free_alig(world->mAudioBusTouched);
    if (hw->mShmem) {
        hw->mShmem->disconnect();
        delete hw->mShmem;
    } else
        free_alig(world->mControlBus);
    free_alig(world->mAudioBus);
    delete[] world->mRGen;

    if (hw) {
#ifndef NO_LIBSNDFILE
        if (hw->mNRTInputFile)
            sf_close(hw->mNRTInputFile);
        if (hw->mNRTOutputFile)
            sf_close(hw->mNRTOutputFile);
        if (hw->mNRTCmdFile)
            fclose(hw->mNRTCmdFile);
#endif
#ifndef NO_NETWORKING
        delete hw->mUdpInPort;
        delete hw->mTcpInPort;
#endif
        delete hw->mUsers;
        delete hw->mAvailableClientIDs;
        delete hw->mClientIDdict;
        delete hw->mNodeLib;
        delete hw->mGraphDefLib;
        delete hw->mQuitProgram;
        delete hw->mAllocPool;
        free_alig(hw);
    }
    free_alig(world);
}

void World_NRTLock(World* world) { reinterpret_cast<SC_Lock*>(world->mNRTLock)->lock(); }

void World_NRTUnlock(World* world) { reinterpret_cast<SC_Lock*>(world->mNRTLock)->unlock(); }

////////////////////////////////////////////////////////////////////////////////

/** @brief Remove a client from the client list.
 *
 *  @note Only call on the NRT thread resp. with the NRT thread locked.
 *
 *  @details This function is called in two places:
 *  1. `NotifyCmd::Stage2` which handles the removal of UDP clients via `/notify 0`.
 *  2. `~SC_TcpConnection` which is called when a TCP connection has been closed
 *
 *  Contrary to UDP, TCP is stateful, i.e. a socket can get closed and we should avoid writing into
 *  it after it has been closed. Since there is no way of knowing if a UDP connection got dropped,
 *  we keep all UDP clients alive and can be reclaimed by a client via the internal logic of `/notify`.
 */
bool World_RemoveClient(World* inWorld, const ReplyAddress& clientAddress) {
    auto* hw = inWorld->hw;

    if (const auto it = hw->mUsers->find(clientAddress); it != hw->mUsers->end()) {
        // make client ID free to be picked up by others again
        const auto clientId = hw->mClientIDdict->at(clientAddress);
        hw->mAvailableClientIDs->push_back(clientId);
        // remove it elsewhere
        hw->mClientIDdict->erase(clientAddress);
        hw->mUsers->erase(it);
        return true;
    }

    return false;
}

////////////////////////////////////////////////////////////////////////////////

SCBool getScopeBuffer(World* inWorld, int index, int channels, int maxFrames, ScopeBufferHnd* hnd) {
    server_shared_memory_creator* shm = inWorld->hw->mShmem;

    scope_buffer_writer writer = shm->get_scope_buffer_writer(index, channels, maxFrames);

    if (writer.valid()) {
        hnd->internalData = writer.buffer;
        hnd->data = writer.data();
        hnd->channels = channels;
        hnd->maxFrames = maxFrames;
        return true;
    } else {
        hnd->internalData = nullptr;
        return false;
    }
}

void pushScopeBuffer(World* inWorld, ScopeBufferHnd* hnd, int frames) {
    scope_buffer_writer writer(reinterpret_cast<scope_buffer*>(hnd->internalData));
    writer.push(frames);
    hnd->data = writer.data();
}

void releaseScopeBuffer(World* inWorld, ScopeBufferHnd* hnd) {
    scope_buffer_writer writer(reinterpret_cast<scope_buffer*>(hnd->internalData));
    server_shared_memory_creator* shm = inWorld->hw->mShmem;
    shm->release_scope_buffer_writer(writer);
}

////////////////////////////////////////////////////////////////////////////////


inline int32 BUFMASK(int32 x) { return (1 << (31 - CLZ(x))) - 1; }

SCErr bufAlloc(SndBuf* buf, int numChannels, int numFrames, double sampleRate) {
    long numSamples = numFrames * numChannels;
    if (numSamples < 1)
        return kSCErr_Failed;
    buf->data = (float*)zalloc(numSamples, sizeof(float));
    if (!buf->data)
        return kSCErr_Failed;

    buf->channels = numChannels;
    buf->frames = numFrames;
    buf->samples = numSamples;
    buf->mask = BUFMASK(numSamples); // for delay lines
    buf->mask1 = buf->mask - 1; // for oscillators
    buf->samplerate = sampleRate;
    buf->sampledur = 1. / sampleRate;

    return kSCErr_None;
}

#include "scsynthsend.h"

void TriggerMsg::Perform() {
    small_scpacket packet;
    packet.adds("/tr");
    packet.maketags(4);
    packet.addtag(',');
    packet.addtag('i');
    packet.addtag('i');
    packet.addtag('f');
    packet.addi(mNodeID);
    packet.addi(mTriggerID);
    packet.addf(mValue);

    for (const auto& addr : *mWorld->hw->mUsers)
        SendReply(&addr, packet.data(), packet.size());
}

static void NodeReplyMsg_RTFree(FifoMsg* msg) {
    // scprintf("NodeReplyMsg_RTFree()\n");
    World_Free(msg->mWorld, msg->mData);
}

void NodeReplyMsg::Perform() {
    small_scpacket packet;
    packet.adds(mCmdName, mCmdNameSize);
    packet.maketags(3 + mNumArgs);
    packet.addtag(',');
    packet.addtag('i');
    packet.addi(mNodeID);
    packet.addtag('i');
    packet.addi(mID);
    for (int i = 0; i < mNumArgs; ++i) {
        packet.addtag('f');
        packet.addf(mValues[i]);
    }

    for (const auto& addr : *mWorld->hw->mUsers)
        SendReply(&addr, packet.data(), packet.size());

    // Free memory in realtime thread
    FifoMsg msg;
    msg.Set(mWorld, NodeReplyMsg_RTFree, nullptr, mRTMemory);
    AudioDriver(mWorld)->SendMsgToEngine(msg);
}


void NodeEndMsg::Perform() {
    small_scpacket packet;
    switch (mState) {
    case kNode_Go:
        packet.adds("/n_go");
        break;
    case kNode_End:
        packet.adds("/n_end");
        break;
    case kNode_On:
        packet.adds("/n_on");
        break;
    case kNode_Off:
        packet.adds("/n_off");
        break;
    case kNode_Move:
        packet.adds("/n_move");
        break;
    case kNode_Info:
        packet.adds("/n_info");
        break;
    }
    if (mIsGroup) {
        packet.maketags(8);
        packet.addtag(',');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addi(mNodeID);
        packet.addi(mGroupID);
        packet.addi(mPrevNodeID);
        packet.addi(mNextNodeID);
        packet.addi(mIsGroup);
        packet.addi(mHeadID);
        packet.addi(mTailID);
    } else {
        packet.maketags(6);
        packet.addtag(',');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addtag('i');
        packet.addi(mNodeID);
        packet.addi(mGroupID);
        packet.addi(mPrevNodeID);
        packet.addi(mNextNodeID);
        packet.addi(mIsGroup);
    }

    for (const auto& addr : *mWorld->hw->mUsers)
        SendReply(&addr, packet.data(), packet.size());
}

void DeleteGraphDefMsg::Perform() {
    for (GraphDef* def = mDefList; def != nullptr;) {
        GraphDef* next = def->mNext;

        // notify clients
        small_scpacket packet;
        packet.adds("/d_removed");
        packet.maketags(2);
        packet.addtag(',');
        packet.addtag('s');
        packet.adds((char*)def->mNodeDef.mName);

        for (const auto& addr : *mWorld->hw->mUsers) {
            SendReply(&addr, packet.data(), packet.size());
        }

        GraphDef_Free(def);

        def = next;
    }
}

void NotifyNoArgs(World* inWorld, char* inString) {
    small_scpacket packet;
    packet.adds(inString);

    for (const auto& addr : *inWorld->hw->mUsers)
        SendReply(&addr, packet.data(), packet.size());
}


SCBool SendMsgToEngine(World* inWorld, FifoMsg* inMsg) { return inWorld->hw->mAudioDriver->SendMsgToEngine(*inMsg); }

SCBool SendMsgFromEngine(World* inWorld, FifoMsg* inMsg) {
    return inWorld->hw->mAudioDriver->SendMsgFromEngine(*inMsg);
}

void SetPrintFunc(PrintFunc func) { gPrint = func; }


int scprintf(const char* fmt, ...) {
    va_list vargs;
    va_start(vargs, fmt);
    if (gPrint)
        return (*gPrint)(fmt, vargs);
    else
        return vprintf(fmt, vargs);
}
