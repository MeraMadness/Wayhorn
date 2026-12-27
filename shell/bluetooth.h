#ifndef WAYHORN_BLUETOOTH_H
#define WAYHORN_BLUETOOTH_H

#include <glib.h>
#include <stdbool.h>

/* Bluetooth through BlueZ on the system bus (org.bluez): adapter power, the device list, connect/disconnect,
 * discovery, and pairing new devices with our own pairing agent (org.bluez.Agent1), which is what BlueZ asks for a code or a yes.
 * Needs the GLib main loop. The state is kept up to date from BlueZ's signals. */

struct bt_dev {
	char path[128];                       /* D-Bus object path */
	char name[96];
	char addr[20];
	char icon[40];                        /* BlueZ's icon hint: audio-card, input-gaming, phone, ... */
	bool paired, connected, trusted;
};

typedef void (*bt_changed_cb)(void *user);

void bt_init(bt_changed_cb cb, void *user);
bool bt_available(void);                  /* BlueZ is on the bus and there is an adapter */
bool bt_powered(void);
bool bt_scanning(void);
int bt_n_devices(void);
const struct bt_dev *bt_device(int i);
int bt_n_connected(void);
const struct bt_dev *bt_first_connected(void);

void bt_set_powered(bool on);
bool bt_discoverable(void);
void bt_set_discoverable(bool on);        /* other devices see this computer; BlueZ ends it by itself after 3 minutes */
const char *bt_adapter_name(void);        /* the name they see */
void bt_connect(const struct bt_dev *d);
void bt_disconnect(const struct bt_dev *d);
void bt_remove(const struct bt_dev *d);   /* forget a device */
void bt_scan(bool on);                    /* discovery; stops by itself after 30 seconds */
const struct bt_dev *bt_by_path(const char *path);
bool bt_named(const struct bt_dev *d);    /* BlueZ names a device after its address until it learns the real name */
bool bt_service(void);                    /* bluetoothd answers */
const char *bt_last_error(void);          /* why switching on or searching did not work, or "" */

/* pairing: one device at a time. bt_pair_start, then look at bt_pairing() after every change */
enum bt_pair_state { BT_PAIR_IDLE, BT_PAIR_PAIRING, BT_PAIR_CONNECTING, BT_PAIR_DONE, BT_PAIR_FAILED };
enum bt_ask { BT_ASK_NONE,
	BT_ASK_CONFIRM,                       /* is `code` also on the device? -> bt_pair_answer(yes, NULL) */
	BT_ASK_ALLOW,                         /* may it pair? -> the same */
	BT_ASK_SHOW,                          /* type `code` on the device (a keyboard); `entered` keys so far. No answer */
	BT_ASK_PIN, BT_ASK_PASSKEY };         /* type the device's code here -> bt_pair_answer(true, "0000") */
struct bt_pairing { enum bt_pair_state state; enum bt_ask ask; char path[128], code[20], error[160]; int entered; bool connected; };
void bt_pair_start(const struct bt_dev *d);
void bt_pair_answer(bool ok, const char *text);
void bt_pair_cancel(void);
const struct bt_pairing *bt_pairing(void);

#endif
