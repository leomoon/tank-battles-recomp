#!/usr/bin/env python3
"""Run the Windows pad dispatcher on Linux with fake XInput and real SDL devices.

Only DLL loading and XInput reports are substituted. Native Windows CTest runs
input_xinput.c without these substitutions.
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
subprocess.run([sys.executable, str(ROOT/'scripts/test_input_mapping.py')], check=True)
source = ROOT/'build-tests/input'
with tempfile.TemporaryDirectory(prefix='tb-xinput-') as directory:
    out = Path(directory)
    text = (source/'cellPad_under_test.c').read_text()
    # Enable the Windows backend without changing the POSIX host primitives.
    text = text.replace('#ifdef _WIN32\n  #define PAD_BACKEND_XINPUT 1',
                        '#if 1\n  #define PAD_BACKEND_XINPUT 1', 1)
    begin = text.index('#if PAD_BACKEND_XINPUT\n  #ifndef WIN32_LEAN_AND_MEAN')
    end = text.index('\n#endif', begin) + len('\n#endif')
    text = text[:begin] + '#include "fake_xinput.h"' + text[end:]
    (out/'cellPad_under_test.c').write_text(text)
    (out/'positions.c').write_text((source/'positions.c').read_text())
    (out/'xinput.c').write_text((ROOT/'tests/input_xinput.c').read_text())
    constants = ['DPAD_UP', 'DPAD_DOWN', 'DPAD_LEFT', 'DPAD_RIGHT', 'START', 'BACK',
                 'LEFT_THUMB', 'RIGHT_THUMB', 'LEFT_SHOULDER', 'RIGHT_SHOULDER',
                 'A', 'B', 'X', 'Y']
    header = '''#include <wchar.h>
typedef void* HMODULE;
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0
#define ERROR_DEVICE_NOT_CONNECTED 1167
typedef struct { WORD wButtons; unsigned char bLeftTrigger, bRightTrigger;
    short sThumbLX, sThumbLY, sThumbRX, sThumbRY; } XINPUT_GAMEPAD;
typedef struct { DWORD dwPacketNumber; XINPUT_GAMEPAD Gamepad; } XINPUT_STATE;
typedef struct { WORD wLeftMotorSpeed, wRightMotorSpeed; } XINPUT_VIBRATION;
static HMODULE LoadLibraryExW(const wchar_t* n, void* r, DWORD f) { return NULL; }
static void* GetProcAddress(HMODULE m, const char* n) { return NULL; }
static void FreeLibrary(HMODULE m) {}
'''
    header += ''.join(f'#define XINPUT_GAMEPAD_{name} {1 << i}\n'
                      for i, name in enumerate(constants))
    (out/'fake_xinput.h').write_text(header)
    flags = shlex.split(subprocess.check_output(['pkg-config', '--cflags', '--libs', 'sdl2'], text=True))
    exe = out/'test'
    subprocess.run(['cc', '-std=gnu17', '-O2', '-UNDEBUG', '-ffunction-sections',
                    '-fdata-sections', '-Wl,--gc-sections', '-I'+str(ROOT),
                    '-I'+str(ROOT/'external/ps3recomp/include'), str(out/'xinput.c'),
                    str(source/'events.o'), *flags, '-pthread', '-lm', '-lstdc++',
                    '-o', str(exe)], check=True)
    env = {k:v for k,v in os.environ.items() if not k.startswith(('SDL_', 'PAD_', 'TB_'))}
    env.update(SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy', SDL_JOYSTICK_HIDAPI='0',
               SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT='0x0000/0x0000')
    subprocess.run([str(exe)], env=env, check=True, timeout=30)
