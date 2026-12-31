// Bench diagnostics on the USB console.
#pragma once

#include <stdbool.h>

// Start the REPL with the diag commands (i2c, pattern, sd, buzz, mem).
void diag_start(void);

// "ble scan off" on the console: no Bluetooth scanning until "ble scan on" (Wi-Fi tests)
bool diag_scan_held(void);

// Draw test pattern 0 (colour bars), 1 (white) or 2 (black).
void diag_test_pattern(int which);
