#ifndef WAYHORN_CPAPPS_H
#define WAYHORN_CPAPPS_H
/* The classic Control Panel items (icon name, title, command; a NULL command means "not available yet"). Shared by the Explorer's Control Panel
 * page and by the address bar's drop-down menus. */
struct cpapp { const char *icon, *label, *cmd; };
#define TERMC(c) "wayhorn-cmd sh -c \"" c "; echo; echo Press Enter to close; read x\""
static const struct cpapp cpapps[] = {
	{ "hardware", "Add Hardware", "wayhorn-explorer --devices" }, { "admin", "Administrative Tools", "wayhorn-taskmgr" }, { "autoplay", "AutoPlay", "wayhorn-explorer --autoplay" },
	{ "backup", "Backup and Restore Center", "wayhorn-explorer ~" }, { "bitlocker", "BitLocker Drive Encryption", NULL }, { "bluetooth", "Bluetooth Devices", "wayhorn-explorer --bluetooth" },
	{ "color", "Color Management", "wayhorn-personalize --page color" }, { "datetime", "Date and Time", "wayhorn-explorer --datetime" }, { "defaults", "Default Programs", "wayhorn-explorer --defaultprograms" },
	{ "devmgr", "Device Manager", "wayhorn-explorer --devices" }, { "ease", "Ease of Access Center", "wayhorn-personalize --page ease" }, { "folderopts", "Folder Options", "wayhorn-explorer --folderopts" },
	{ "fonts", "Fonts", "wayhorn-explorer ~/.local/share/fonts" }, { "game", "Game Controllers", "wayhorn-explorer --gamectl" }, { "indexing", "Indexing Options", NULL },
	{ "internet", "Internet Options", NULL }, { "iscsi", "iSCSI Initiator", NULL }, { "keyboard", "Keyboard", "wayhorn-explorer --keyboard" },
	{ "mouse", "Mouse", "wayhorn-personalize --page mouse" }, { "network", "Network and Sharing Center", "wayhorn-network" }, { "offline", "Offline Files", NULL },
	{ "parental", "Parental Controls", NULL }, { "pen", "Pen and Input Devices", NULL }, { "people", "People Near Me", NULL },
	{ "perf", "Performance Information and Tools", "wayhorn-explorer --performance" }, { "personalize", "Personalization", "wayhorn-personalize" }, { "phone", "Phone and Modem Options", NULL },
	{ "power", "Power Options", "wayhorn-explorer --power" }, { "printers", "Printers", "wayhorn-explorer printers:" }, { "problem", "Problem Reports and Solutions", "wayhorn-explorer --problems" },
	{ "prog", "Programs and Features", "wayhorn-explorer --programs" }, { "clock", "Regional and Language Options", "wayhorn-explorer --regional" }, { "scanners", "Scanners and Cameras", NULL },
	{ "sec", "Security Center", "@system" }, { "sound", "Sound", "wayhorn-mixer" }, { "speech", "Speech Recognition Options", NULL },
	{ "sync", "Sync Center", NULL }, { "system", "System", "@system" }, { "tablet", "Tablet PC Settings", NULL },
	{ "taskbar", "Taskbar and Start Menu", "wayhorn-taskprops" }, { "tts", "Text to Speech", NULL }, { "user", "User Accounts", "wayhorn-explorer --users" },
	{ "x32", "View 32-bit Control Panel Items", NULL }, { "welcome", "Welcome Center", "wayhorn-explorer --welcome" }, { "cardspace", "Windows CardSpace", NULL },
	{ "defender", "Windows Defender", NULL }, { "firewall", "Windows Firewall", "wayhorn-explorer --firewall" }, { "system", "Wayhorn Settings", "wayhorn-explorer --settings" }, { "sidebar", "Wayhorn Sidebar Properties", "wayhorn-sbprops" },
	{ "sideshow", "Windows SideShow", NULL }, { "update", "Windows Update", "wayhorn-explorer --update" },
};
#define N_CPAPPS ((int)(sizeof cpapps / sizeof *cpapps))
#endif
