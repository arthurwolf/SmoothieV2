#pragma once

// The boot log keeps a copy of everything printf outputs while the system starts up,
// so users without a uart adapter can still see what was wrong with their config.
//
// The copy is held in a temporary buffer during startup, then saved to BOOT_LOG_FILE
// (only if it differs from what is already there, to avoid needless sdcard writes),
// and the buffer is freed. Only the ERROR, FATAL and WARNING lines are kept in memory,
// so they can be shown when a console (USB or network) connects.

#define BOOT_LOG_FILE "/sd/boot.log"

// start capturing, call once from main() right after setup_xprintf()
void boot_log_start();

// stop capturing, save the log to the sdcard and free the buffer.
// call once from the command thread at the end of startup, before any command can use the sdcard
void boot_log_finish();

// the ERROR, FATAL and WARNING lines found during startup, with a heading line,
// or nullptr if there were none (or startup has not finished yet)
const char *boot_log_problems();
