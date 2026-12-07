/* wayhorn-sound: play one of Vista's sound events as Personalization > Sounds has set it up.
 *   wayhorn-sound <event> [--wait <ms>]
 * event: WindowsLogon, WindowsLogoff, SystemExit, SystemAsterisk, .Default, ... (the registry names of ui.c's table), or Startup.
 * --wait: return only when the sound has played (at most <ms>): the Log Off and Shut Down commands use it. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: wayhorn-sound <event> [--wait <ms>]\n"); return 2; }
	ui_init();
	if (argc > 3 && !strcmp(argv[2], "--wait")) ui_play_sound_wait(argv[1], atoi(argv[3]));
	else ui_play_sound(argv[1]);
	return 0;
}
