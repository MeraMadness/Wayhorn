#ifndef WAYHORN_BLUETOOTH_H
#define WAYHORN_BLUETOOTH_H

#include <glib.h>
#include <stdbool.h>

/* Bluetooth through BlueZ on the system bus (org.bluez): adapter power, the device list, connect/disconnect,
 * pairing new devices (through `bluetoothctl`, which brings its own pairing agent) and discovery.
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
void bt_connect(const struct bt_dev *d);
void bt_disconnect(const struct bt_dev *d);
void bt_pair(const struct bt_dev *d);     /* pair, trust and connect an unpaired device */
void bt_scan(bool on);                    /* discovery; stops by itself after 30 seconds */

#endif
