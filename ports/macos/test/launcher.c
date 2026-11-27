/*
 * launcher.c - "Launch Meritous", for unattended tests in an emulator.
 * Placed in the test system's Startup Items folder, it starts
 * "Macintosh HD:Meritous:Meritous" when the Mac boots and quits.  If the
 * build's own disk image (volume "Meritous") is attached, as when testing
 * from a read-only disk, the copy there is started instead.  Classic
 * Mac OS has no command line, and an alias made on the host would not
 * survive the game folder being replaced by each new build.
 */
#include <string.h>
#include <Quickdraw.h>
#include <Fonts.h>
#include <Windows.h>
#include <Menus.h>
#include <TextEdit.h>
#include <Dialogs.h>
#include <Processes.h>
#include <Files.h>

int main(void)
{
	LaunchParamBlockRec lp;
	FSSpec spec;

	InitGraf(&qd.thePort);
	InitFonts();
	InitWindows();
	InitMenus();
	TEInit();
	InitDialogs(NULL);
	InitCursor();

	if (FSMakeFSSpec(0, 0, "\pMeritous:Meritous:Meritous", &spec) != noErr
	    && FSMakeFSSpec(0, 0, "\pMacintosh HD:Meritous:Meritous", &spec) != noErr)
		return 1;
	memset(&lp, 0, sizeof(lp));
	lp.launchBlockID = extendedBlock;
	lp.launchEPBLength = extendedBlockLen;
	lp.launchControlFlags = launchContinue | 0x0800;   /* launchNoFileFlags */
	lp.launchAppSpec = &spec;
	LaunchApplication(&lp);
	return 0;
}
