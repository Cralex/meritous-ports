/*
 * needppc.c - the 68k part of the Meritous application.
 *
 * Meritous is PowerPC code (the data fork, loaded through the 'cfrg'
 * resource).  A 68k Mac ignores that and runs the application's CODE
 * resources instead; without any, it fails with error -192 (resource not
 * found).  This stub is those CODE resources: it says the game needs a
 * PowerPC Mac and quits.  Built with Retro68's 68k compiler and merged into
 * the application by Makefile.macos.
 */
#include <Quickdraw.h>
#include <Fonts.h>
#include <Windows.h>
#include <Menus.h>
#include <TextEdit.h>
#include <Dialogs.h>

#define ALERT_NEEDS_PPC 129     /* meritous.r */

int main(void)
{
	InitGraf(&qd.thePort);
	InitFonts();
	InitWindows();
	InitMenus();
	TEInit();
	InitDialogs(NULL);
	InitCursor();
	StopAlert(ALERT_NEEDS_PPC, NULL);
	return 0;
}
