/*
 * meritous.r - resources for the classic Mac OS version of Meritous
 * (compiled with Retro68's Rez).  Used in place of Retro68's
 * RetroPPCAPPL.r, whose 1 MB partition and default stack are too small.
 */
#include "Processes.r"
#include "CodeFragments.r"
#include "MacTypes.r"

/* A 3 MB stack, as when the game kept a 1.2 MB array on the stack in main()
 * (now on the heap); it still has local arrays of up to 80 KB. */
resource 'cfrg' (0) {
	{
		kPowerPCCFragArch, kIsCompleteCFrag, kNoVersionNum, kNoVersionNum,
		3 * 1024 * 1024, kNoAppSubFolder,
		kApplicationCFrag, kDataForkCFragLocator, kZeroOffset, kCFragGoesToEOF,
		"Meritous"
	}
};

/* About 9 MB of heap in play (the dungeon, monsters, images, a music
 * module), the 3 MB stack, and room to spare. */
resource 'SIZE' (-1) {
	reserved,
	ignoreSuspendResumeEvents,
	reserved,
	cannotBackground,
	needsActivateOnFGSwitch,
	backgroundAndForeground,
	dontGetFrontClicks,
	ignoreChildDiedEvents,
	is32BitCompatible,
	notHighLevelEventAware,
	onlyLocalHLEvents,
	notStationeryAware,
	dontUseTextEditServices,
	reserved,
	reserved,
	reserved,
	32 * 1024 * 1024,
	20 * 1024 * 1024
};

/* The Finder icon: icon.r is made at build time by mkicon.py from the
 * game's window icon (dat/i/icon.png and dat/d/iconmask.dat).  The bundle
 * ties the icons to the application's type and creator; the build sets the
 * file's "has bundle" flag so that the Finder reads it. */
#include "icon.r"

resource 'FREF' (128) {
	'APPL', 0, ""
};

resource 'BNDL' (128) {
	'MRTS', 0,
	{
		'ICN#', { 0, 128 },
		'FREF', { 0, 128 }
	}
};

/* The owner ("signature") resource the bundle refers to. */
data 'MRTS' (0) {
	$"0D" "Meritous 1.2 "
};

/* Shown at start-up when the game's folder can't be written to, so saving
 * would fail without a word. */
resource 'ALRT' (128) {
	{ 0, 0, 150, 400 }, 128,
	{
		OK, visible, sound1,
		OK, visible, sound1,
		OK, visible, sound1,
		OK, visible, sound1
	},
	alertPositionMainScreen
};

resource 'DITL' (128) {
	{
		{ 116, 300, 136, 386 }, Button { enabled, "Play Anyway" },
		{ 116, 206, 136, 286 }, Button { enabled, "Quit" },
		{ 10, 72, 106, 386 }, StaticText { disabled,
			"Meritous can't save games here: its folder is on a locked "
			"or read-only disk.\0x0D\0x0DYou can still play, but saving won't work. "
			"To save, copy the Meritous folder to a disk you can write to." }
	}
};

/* Shown by the 68k stub (needppc.c) on a Mac without a PowerPC. */
resource 'ALRT' (129) {
	{ 0, 0, 110, 360 }, 129,
	{
		OK, visible, sound1,
		OK, visible, sound1,
		OK, visible, sound1,
		OK, visible, sound1
	},
	alertPositionMainScreen
};

resource 'DITL' (129) {
	{
		{ 76, 266, 96, 346 }, Button { enabled, "Quit" },
		{ 10, 72, 66, 346 }, StaticText { disabled,
			"Meritous needs a Power Macintosh: a Mac with a PowerPC "
			"processor." }
	}
};

resource 'vers' (1) {
	0x01, 0x20, release, 0x00, verUS,
	"1.2",
	"1.2, Mac OS port"
};
