//
//   keynames.h
//
//   The names of the controls in the game's prompts.  Builds for a gamepad
//   (MERITOUS_DREAMCAST_BUTTONS) name its buttons instead of keys; the
//   help file (dat/d/helpfile.txt) is replaced on those systems too.
//   Builds for a system with several kinds of controller
//   (MERITOUS_PORT_KEYNAMES) ask the port, which names the buttons of the
//   controller last used.
//
//   This file is part of Meritous, under the GNU GPL version 3 or later.
//

#ifndef MERITOUS_KEYNAMES_H
#define MERITOUS_KEYNAMES_H

#if defined(MERITOUS_PORT_KEYNAMES)
enum { PORT_KEY_ACTIVATE, PORT_KEY_HELP, PORT_TXT_TELEPORT_1, PORT_TXT_TELEPORT_2, PORT_TXT_CONFIRM };
char *port_key_text(int which);
#define KEY_ACTIVATE   port_key_text(PORT_KEY_ACTIVATE)
#define KEY_HELP       port_key_text(PORT_KEY_HELP)
#define TXT_TELEPORT_1 port_key_text(PORT_TXT_TELEPORT_1)
#define TXT_TELEPORT_2 port_key_text(PORT_TXT_TELEPORT_2)
#define TXT_CONFIRM    port_key_text(PORT_TXT_CONFIRM)
#elif defined(MERITOUS_DREAMCAST_BUTTONS)
#define KEY_ACTIVATE   "B"           /* Enter */
#define KEY_HELP       "Y"           /* H */
#define TXT_TELEPORT_1 "Use the D-pad to locate a checkpoint. Press B to"
#define TXT_TELEPORT_2 "teleport to this checkpoint. Press Start or X once you are done."
#define TXT_CONFIRM    "Press B to confirm."
#else
#define KEY_ACTIVATE   "ENTER"
#define KEY_HELP       "H"
#define TXT_TELEPORT_1 "Use the movement keys to locate a checkpoint. Press ENTER to"
#define TXT_TELEPORT_2 "teleport to this checkpoint. Press ESCAPE or TAB once you are done."
#define TXT_CONFIRM    "Press enter to confirm."
#endif

#ifdef MERITOUS_CONTROLLER_WARNING
// Provided by a console port: a message while no controller is connected,
// or NULL.  Asked twice a second, so it must be quick.  The game pauses
// while there's a message (ControllerWarning in levelblit.c).
const char *port_controller_warning(void);
#endif

#endif
