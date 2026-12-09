#pragma once

#include <FS.h>

// Removes a scratch/temp file WITHOUT producing the ESP32 VFS E-level line
// "[E][vfs_api.cpp:182] remove(): ... does not exists or is directory".
//
// Why: LittleFS.remove() of an ABSENT path logs that error, and LittleFS.exists() is not a way out -
// it opens the path for reading and logs "[E][vfs_api.cpp:105] open(): ... does not exist" instead
// (both verified on the board, 09/12/2026). Opening with "w" is silent and creates the file, so the
// remove right after always finds something to delete. Cost: one scratch file created and deleted per
// call, which only happens at boot.
inline void removeScratchFile(fs::FS &fs, const char *path) {
   File scratch = fs.open(path, "w");

   if (!scratch) {
      return;
   }

   scratch.close();
   fs.remove(path);
}
