#pragma once

// A command line on the USB serial port: every setting the Wi-Fi page can
// change, read and written from a terminal with the gauge plugged into a
// computer. The access point needs the radio, which costs the OBD link its
// airtime; this costs nothing, so it is the quicker way to change a threshold
// at a desk. Keys and gauge names match the settings page.
//
// Compiled in unless SERIAL_CONSOLE is 0 in config.h, when both calls vanish.

void console_begin();  // one banner line, so an attached terminal knows `help` is there
void console_poll();   // from loop(): reads what has arrived and runs at most one command
