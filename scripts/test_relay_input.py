"""Check that one physical controller cannot operate both local relay peers."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(sys.platform.startswith('linux'), 'Linux relay fixture only')
class RelayInput(unittest.TestCase):
    def test_focus_and_injected_controls(self):
        cc = shutil.which('cc')
        if not cc or not shutil.which('pkg-config'):
            self.skipTest('C compiler and SDL headers required')
        flags = subprocess.run(['pkg-config', '--cflags', 'sdl2'], capture_output=True, text=True)
        if flags.returncode:
            self.skipTest('SDL headers required')
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            (out / 'mock.c').write_text(r'''
#include <SDL2/SDL.h>
static int focused;
void fixture_focus(int value) { focused=value; }
SDL_Window *SDL_GetKeyboardFocus(void) { return focused?(SDL_Window*)1:NULL; }
SDL_Window *SDL_GetWindowFromID(Uint32 id) { return (SDL_Window*)2; }
const Uint8 *SDL_GetKeyboardState(int *n) {
 static Uint8 keys[SDL_NUM_SCANCODES];keys[SDL_SCANCODE_Z]=1;
 if(n)*n=SDL_NUM_SCANCODES;return keys;
}
Uint8 SDL_GameControllerGetButton(SDL_GameController *c,SDL_GameControllerButton b) {return b==SDL_CONTROLLER_BUTTON_B;}
Sint16 SDL_GameControllerGetAxis(SDL_GameController *c,SDL_GameControllerAxis a) {return 1234;}
''')
            (out / 'check.c').write_text(r'''
#include <SDL2/SDL.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
void fixture_focus(int);
static void inject(const char *value) {
 FILE *f=fopen(getenv("TB_TEST_INPUT_FILE"),"w");assert(f);fputs(value,f);fclose(f);
}
int main(void) {
 inject("0");fixture_focus(0);
 assert(!SDL_GetKeyboardState(NULL)[SDL_SCANCODE_Z]);
 assert(!SDL_GameControllerGetButton(NULL,SDL_CONTROLLER_BUTTON_B));
 assert(!SDL_GameControllerGetAxis(NULL,SDL_CONTROLLER_AXIS_LEFTX));
 fixture_focus(1);
 assert(SDL_GetKeyboardState(NULL)[SDL_SCANCODE_Z]);
 assert(SDL_GameControllerGetButton(NULL,SDL_CONTROLLER_BUTTON_B));
 assert(SDL_GameControllerGetAxis(NULL,SDL_CONTROLLER_AXIS_LEFTX)==1234);
 fixture_focus(0);inject("29");
 assert(SDL_GetKeyboardState(NULL)[SDL_SCANCODE_Z]);
 assert(SDL_GetKeyboardFocus());
 assert(SDL_GameControllerGetButton(NULL,SDL_CONTROLLER_BUTTON_A));
 assert(!SDL_GameControllerGetButton(NULL,SDL_CONTROLLER_BUTTON_B));
 inject("79");assert(SDL_GameControllerGetAxis(NULL,SDL_CONTROLLER_AXIS_LEFTX)==32767);
 inject("0");assert(!SDL_GetKeyboardFocus());return 0;
}
''')
            for source, output in [(out / 'mock.c', out / 'mock.so'),
                                   (ROOT / 'tests/rpcn/relay/input_driver.c', out / 'input.so')]:
                subprocess.run([cc, '-shared', '-fPIC', *flags.stdout.split(), str(source), '-ldl', '-o', str(output)], check=True)
            subprocess.run([cc, *flags.stdout.split(), str(out / 'check.c'), str(out / 'mock.so'), '-o', str(out / 'check')], check=True)
            subprocess.run([str(out / 'check')], check=True, env={**os.environ,
                'LD_PRELOAD': str(out / 'input.so'), 'TB_TEST_INPUT_FILE': str(out / 'keys')})


if __name__ == '__main__':
    unittest.main()
