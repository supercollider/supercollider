/*
    Parent process watcher
    Copyright (c) 2026 Christof Ressi. All rights reserved.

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

#include "SC_ParentProcessWatcher.hpp"

#include <cassert>
#include <sstream>

#ifdef _WIN32
#    include <windows.h>
#else
#    include <unistd.h>
#    include "nova-tt/thread_priority.hpp"
#endif

ParentProcessWatcher::~ParentProcessWatcher() { stop(); }

void ParentProcessWatcher::start(int parentPid, Callback callback) {
    assert(!mRunning);

#ifdef _WIN32
    // In theory, there is a race condition because by the time we get here, the parent
    // might have already died and the PID might have been reused by another process.
    // In practice, this is very unlikely.
    HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, parentPid);
    if (!handle) {
        std::stringstream ss;
        ss << "OpenProcess() failed with error code " << GetLastError();
        throw std::runtime_error(ss.str());
    }
    mHandle = static_cast<void*>(handle);
#endif

    mRunning = true;
    mThread = std::thread(&ParentProcessWatcher::threadFunc, this, parentPid, std::move(callback));
}

void ParentProcessWatcher::stop() noexcept {
    if (mThread.joinable()) {
        {
            std::lock_guard lock(mMutex);
            mRunning = false;
            mCondVar.notify_all();
        }
        mThread.join();
    }

#ifdef _WIN32
    if (auto handle = static_cast<HANDLE>(mHandle)) {
        CloseHandle(handle);
        mHandle = nullptr;
    }
#endif
}

void ParentProcessWatcher::threadFunc(int pid, Callback callback) {
    // set low thread priority
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#else
    nova::thread_set_priority(0);
#endif

    for (;;) {
        {
            std::unique_lock lock(mMutex);
            mCondVar.wait_for(lock, std::chrono::milliseconds(checkIntervalMillis));
            if (!mRunning)
                return; // we have been stopped
        }

        // timed out -> check if parent is alive
#ifdef _WIN32
        auto handle = static_cast<HANDLE>(mHandle);
        bool alive = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
#else
        // check if we have been reparented
        bool alive = getppid() == pid;
#endif
        if (!alive) {
            callback();
            break;
        }
    }
}
