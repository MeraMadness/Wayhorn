#ifndef VISTA_CPAPPS_H
#define VISTA_CPAPPS_H
/* The classic Control Panel items (icon name, title, command; a NULL command means "not available yet"). Shared by the Explorer's Control Panel
 * page and by the address bar's drop-down menus. */
struct cpapp { const char *icon, *label, *cmd; };
#define TERMC(c) "vista-cmd sh -c \"" c "; echo; echo Press Enter to close; read x\""
static const struct cpapp cpapps[] = {
	{ "hardware", "Add Hardware", "vista-explorer --devices" }, { "admin", "Administrative Tools", "vista-taskmgr" }, { "autoplay", "AutoPlay", NULL },
	{ "backup", "Backup and Restore Center", "vista-explorer ~" }, { "bitlocker", "BitLocker Drive Encryption", NULL }, { "bluetooth", "Bluetooth Devices", "vista-explorer --bluetooth" },
	{ "color", "Color Management", "vista-personalize --page color" }, { "datetime", "Date and Time", "vista-explorer --datetime" }, { "defaults", "Default Programs", NULL },
	{ "devmgr", "Device Manager", "vista-explorer --devices" }, { "ease", "Ease of Access Center", "vista-personalize --page ease" }, { "folderopts", "Folder Options", "vista-explorer --folderopts" },
	{ "fonts", "Fonts", "vista-explorer ~/.local/share/fonts" }, { "game", "Game Controllers", "vista-explorer --gamectl" }, { "indexing", "Indexing Options", NULL },
	{ "internet", "Internet Options", NULL }, { "iscsi", "iSCSI Initiator", NULL }, { "keyboard", "Keyboard", "vista-explorer --keyboard" },
	{ "mouse", "Mouse", "vista-personalize --page mouse" }, { "network", "Network and Sharing Center", "vista-network" }, { "offline", "Offline Files", NULL },
	{ "parental", "Parental Controls", NULL }, { "pen", "Pen and Input Devices", NULL }, { "people", "People Near Me", NULL },
	{ "perf", "Performance Information and Tools", "vista-taskmgr" }, { "personalize", "Personalization", "vista-personalize" }, { "phone", "Phone and Modem Options", NULL },
	{ "power", "Power Options", "vista-explorer --power" }, { "printers", "Printers", "vista-explorer printers:" }, { "problem", "Problem Reports and Solutions", NULL },
	{ "prog", "Programs and Features", "vista-explorer --programs" }, { "clock", "Regional and Language Options", "vista-explorer --regional" }, { "scanners", "Scanners and Cameras", NULL },
	{ "sec", "Security Center", "@system" }, { "sound", "Sound", "vista-mixer" }, { "speech", "Speech Recognition Options", NULL },
	{ "sync", "Sync Center", NULL }, { "system", "System", "@system" }, { "tablet", "Tablet PC Settings", NULL },
	{ "taskbar", "Taskbar and Start Menu", "vista-taskprops" }, { "tts", "Text to Speech", NULL }, { "user", "User Accounts", "vista-explorer --users" },
	{ "x32", "View 32-bit Control Panel Items", NULL }, { "welcome", "Welcome Center", "vista-explorer --welcome" }, { "cardspace", "Windows CardSpace", NULL },
	{ "defender", "Windows Defender", NULL }, { "firewall", "Windows Firewall", "vista-explorer --firewall" }, { "sidebar", "Windows Sidebar Properties", "vista-sbprops" },
	{ "sideshow", "Windows SideShow", NULL }, { "update", "Windows Update", "vista-explorer --update" },
};
#define N_CPAPPS ((int)(sizeof cpapps / sizeof *cpapps))
#endif
