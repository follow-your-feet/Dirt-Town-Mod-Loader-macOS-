// Starts the game again: a shell waits for this game to quit, then starts it the way it was started (through the
// app, which sets DT_MODLOADER_APP, or straight with the loader); then the game is asked to quit, as Cmd+Q does.
#include "loader.h"
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

extern char **environ;

void ml_restart(void) {
    Dl_info info;
    char exe[1024], pid[16];
    uint32_t n = sizeof exe;
    if (!dladdr((void *)ml_restart, &info) || _NSGetExecutablePath(exe, &n)) return;
    snprintf(pid, sizeof pid, "%d", getpid());
    setenv("DT_RESTART_PID", pid, 1);
    setenv("DT_RESTART_LIB", info.dli_fname, 1);
    setenv("DT_RESTART_EXE", exe, 1);
    char *argv[] = {"/bin/sh", "-c",
                    "while kill -0 \"$DT_RESTART_PID\" 2>/dev/null; do sleep 0.2; done; "
                    "[ -n \"$DT_MODLOADER_APP\" ] && exec open -n \"$DT_MODLOADER_APP\"; "
                    "cd \"${DT_RESTART_EXE%/*}\" && export SteamAppId=5275590 SteamGameId=5275590 "
                    "DYLD_INSERT_LIBRARIES=\"$DT_RESTART_LIB\" && exec \"$DT_RESTART_EXE\"",
                    NULL};
    pid_t child;
    if (posix_spawn(&child, argv[0], NULL, NULL, argv, environ)) return;
    ml_log("restart: the game quits and starts again");
    id app = ((id(*)(Class, SEL))objc_msgSend)(objc_getClass("NSApplication"), sel_getUid("sharedApplication"));
    ((void (*)(id, SEL, id))objc_msgSend)(app, sel_getUid("terminate:"), nil);
}
