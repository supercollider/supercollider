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

#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

//! @brief Watch and handle parent process termination.
//! This class spawns a background thread that periodically checks whether
//! the parent process is still alive. If it detects that the process is gone,
//! it calls the provided callback function.
//! This is typically used to automatically shut down child processes after
//! the parent process has crashed.
class ParentProcessWatcher {
public:
    using Callback = std::function<void()>;

    ParentProcessWatcher() = default;

    //! @brief destructor. Automatically stops the background thread if necessary.
    ~ParentProcessWatcher();

    //! @brief Start the background thread
    //! @param parentPid The parent process PID
    //! @param callback The function that should be called if the process dies.
    //! @throw std::runtime_error on failure
    void start(int parentPid, Callback callback);

    //! @brief Stop the background thread
    void stop() noexcept;

private:
    static constexpr int checkIntervalMillis = 100;

    void threadFunc(int pid, Callback callback);

    std::condition_variable mCondVar;
    std::mutex mMutex;
    std::thread mThread;
    bool mRunning = false;
    void* mHandle = nullptr;
};
