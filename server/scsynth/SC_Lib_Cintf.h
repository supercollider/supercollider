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

#pragma once

#include "SC_Lib.h"
#include "SC_Reply.h"
#include "SC_OSC_Commands.h"

struct World;

typedef SCErr (*SC_CommandFunc)(World* inWorld, int32 inSize, const char* inData, const ReplyAddress* inReply);

class SC_LibCmd : public SC_NamedObj {
public:
    SC_LibCmd(SC_CommandFunc inFunc);

    SCErr Perform(World* inWorld, const char* inData, int32 inSize, const ReplyAddress* inReply);

private:
    SC_CommandFunc mFunc;
};

extern Malloc gMalloc;
extern HashTable<class SC_LibCmd, Malloc>* gCmdLib;

void initializeLibrary(const char* ugensPluginPath, bool excludeExtensionDirs);
void deinitializeLibrary(bool unloadPlugins);

SCErr NewCommand(const char* inPath, uint32 inCommandNumber, SC_CommandFunc inFunc);

extern SC_LibCmd* gCmdArray[NUMBER_OF_COMMANDS];
