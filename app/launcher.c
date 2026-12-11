// The app's executable: runs launcher.sh from the app's Resources (a signed, notarized app needs a Mach-O one).
#include <libgen.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int main(void) {
    char exe[PATH_MAX], real[PATH_MAX], script[PATH_MAX + 32];
    uint32_t n = sizeof exe;
    if (_NSGetExecutablePath(exe, &n) || !realpath(exe, real)) return 1;
    snprintf(script, sizeof script, "%s/../Resources/launcher.sh", dirname(real));
    execl("/bin/zsh", "zsh", script, (char *)NULL);
    perror("zsh");
    return 1;
}
