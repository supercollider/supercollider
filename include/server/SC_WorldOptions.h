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

// PLEASE NOTE:
// libscsynth API might change across minor versions.
// Always make sure, when using libscsynth as a shared library, that binary and headers come from the same minor
// version.

#pragma once

#include <stdarg.h>
#include "SC_Reply.h"
#include "SC_Types.h"
#include "SC_Export.h"

typedef int (*PrintFunc)(const char* format, va_list ap);

struct WorldOptions {
    WorldOptions() {}

    // general options
    int mVerbosity = 0;
    const char* mUGensPluginPath = nullptr;
    const char* mRestrictedPath = nullptr;
    bool mExcludeExtensionDirs = false;
    bool mLoadGraphDefs = true;

    // synth options
    uint32 mBufLength = 64;
    uint32 mNumControlBusChannels = 16384;
    uint32 mNumAudioBusChannels = 1024;
    uint32 mNumBuffers = 1024;
    uint32 mMaxNodes = 1024;
    uint32 mMaxGraphDefs = 1024;
    uint32 mMaxWireBufs = 64;
    uint32 mNumRGens = 64;
    uint32 mRealTimeMemorySize = 8192; // in kilobytes

    // audio options
    uint32 mNumInputBusChannels = 8;
    uint32 mNumOutputBusChannels = 8;
    uint32 mPreferredSampleRate = 0;
    uint32 mPreferredHardwareBufferFrameSize = 0;
    const char* mInDeviceName = nullptr;
    const char* mOutDeviceName = nullptr;
#ifdef __APPLE__
    const char* mInputStreamsEnabled = nullptr;
    const char* mOutputStreamsEnabled = nullptr;
    /** @brief Absolute amplitude value outputs will be clipped to.
     *  Set to <= 0 or inf to completely disable clipping. */
    float mSafetyClipThreshold = 1.26; // ca. 2 dB
#else
    float mSafetyClipThreshold = 0; // no clipping
#endif

    // networking options
    const char* mPassword = nullptr;
    uint32 mMaxLogins = 32;
    bool mRendezvous = true;

    // NRT synthesis options
    bool mRealTime = true;
    const char* mNonRealTimeCmdFilename = nullptr;
    const char* mNonRealTimeInputFilename = nullptr;
    const char* mNonRealTimeOutputFilename = nullptr;
    const char* mNonRealTimeOutputHeaderFormat = nullptr;
    const char* mNonRealTimeOutputSampleFormat = nullptr;

    // advanced options
    bool mMemoryLocking = false;
    int mSharedMemoryID = 0;
    int mNumSharedControls = 0;
    float* mSharedControls = nullptr;

#ifdef SC_BELA
    // Bela options
    uint32 mBelaAnalogInputChannels;
    uint32 mBelaAnalogOutputChannels;
    uint32 mBelaDigitalChannels;
    float mBelaHeadphoneLevel;
    float mBelaPgaGainLeft;
    float mBelaPgaGainRight;
    bool mBelaSpeakerMuted;
    float mBelaDacLevel;
    float mBelaAdcLevel;
    uint32 mBelaNumMuxChannels;
    uint32 mBelaPru;
    uint32 mBelaMaxScopeChannels;
#endif // SC_BELA
};

struct SndBuf;
struct World;

SCSYNTH_DLLEXPORT_C void SetPrintFunc(PrintFunc func);
SCSYNTH_DLLEXPORT_C World* World_New(WorldOptions* inOptions);
SCSYNTH_DLLEXPORT_C void World_Cleanup(World* inWorld, bool unloadPlugins = false);
SCSYNTH_DLLEXPORT_C void World_NonRealTimeSynthesis(World* inWorld, struct WorldOptions* inOptions);
#ifndef NO_NETWORKING
SCSYNTH_DLLEXPORT_C bool World_OpenUDP(World* inWorld, const char* bindTo, int inPort);
SCSYNTH_DLLEXPORT_C bool World_OpenTCP(World* inWorld, const char* bindTo, int inPort, int inMaxConnections,
                                       int inBacklog);
#endif
SCSYNTH_DLLEXPORT_C void World_WaitForQuit(World* inWorld, bool unloadPlugins = false);
SCSYNTH_DLLEXPORT_C void World_Quit(World* inWorld);
SCSYNTH_DLLEXPORT_C bool World_SendPacket(World* inWorld, int inSize, const char* inData, ReplyFunc inFunc);
SCSYNTH_DLLEXPORT_C bool World_SendPacketWithContext(World* inWorld, int inSize, const char* inData, ReplyFunc inFunc,
                                                     void* inContext);
SCSYNTH_DLLEXPORT_C int World_CopySndBuf(World* world, uint32 index, struct SndBuf* outBuf, bool onlyIfChanged,
                                         bool* didChange);
SCSYNTH_DLLEXPORT_C int scprintf(const char* fmt, ...);
