/*
    SuperCollider real time audio synthesis system
    Copyright (c) 2002 Jordan Henderson. All rights reserved.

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

// RealtimeSanitizer (clang -fsanitize=realtime, CMake option SC_RTSAN).
// SC_RTSAN_NONBLOCKING goes after a function's parameter list and marks it as real-time:
// any blocking call made while it runs (malloc, locks, I/O, ...) is reported.
// SC_RTSAN_ALLOW_BLOCKING_SCOPE exempts the rest of the enclosing block.
// Both expand to nothing when the sanitizer is off.

#if defined(__has_feature)
#    if __has_feature(realtime_sanitizer)
#        define SC_RTSAN_ENABLED 1
#    endif
#endif

#ifdef SC_RTSAN_ENABLED
#    include <sanitizer/rtsan_interface.h>
#    define SC_RTSAN_NONBLOCKING [[clang::nonblocking]]
#    define SC_RTSAN_ALLOW_BLOCKING_SCOPE __rtsan::ScopedDisabler scRtsanAllowBlockingScope
#else
#    define SC_RTSAN_NONBLOCKING
#    define SC_RTSAN_ALLOW_BLOCKING_SCOPE
#endif
