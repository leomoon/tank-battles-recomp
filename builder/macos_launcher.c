/* Main executable of Tank Battles Builder.app: runs the staged Python builder
 * window from the bundle's own Resources, whatever the working directory is
 * (Finder starts apps in "/"). No other program on the machine is used. */
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    char raw[PATH_MAX], real[PATH_MAX];
    uint32_t size = sizeof raw;
    if (_NSGetExecutablePath(raw, &size) != 0 || !realpath(raw, real)) {
        fprintf(stderr, "Tank Battles Builder: cannot locate itself\n");
        return 1;
    }
    char* slash = strrchr(real, '/');          /* .../Contents/MacOS/TankBattlesBuilder */
    if (!slash) return 1;
    *slash = 0;
    slash = strrchr(real, '/');                /* .../Contents */
    if (!slash) return 1;
    *slash = 0;
    /* Every child Python inherits this: bytecode must never be written into the sealed app. */
    setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
    char python[PATH_MAX], script[PATH_MAX];
    snprintf(python, sizeof python, "%s/Resources/toolchain/python/bin/python3", real);
    snprintf(script, sizeof script, "%s/Resources/scripts/builder_app.py", real);
    char** arguments = calloc((size_t)argc + 6, sizeof *arguments);
    int n = 0;
    arguments[n++] = python;
    arguments[n++] = "-E"; arguments[n++] = "-s"; arguments[n++] = "-B";   /* ignore the user's Python environment */
    arguments[n++] = script;
    for (int i = 1; i < argc; i++)
        if (strncmp(argv[i], "-psn_", 5) != 0) arguments[n++] = argv[i];   /* Launch Services' serial number */
    execv(python, arguments);
    perror("Tank Battles Builder: cannot start the bundled Python");
    return 1;
}
