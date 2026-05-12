#ifndef DBTERM_CONFIG_H
#define DBTERM_CONFIG_H

/* dbterm — compile-time configuration. Edit and rebuild. */

#ifndef CTRL
#define CTRL(c) ((c) & 0x1f)
#endif

/* --- input --- */
#define PREFIX_KEY            CTRL('a')
#define PREFIX_TIMEOUT_MS     1500

/* --- limits --- */
#define MAX_WINDOWS           9
#define MIN_PANE_W            10
#define MIN_PANE_H            3

/* --- borders --- */
#define USE_UTF8_BORDERS      1
#define BORDER_CHAR_V         0x2502  /* │ */
#define BORDER_CHAR_H         0x2500  /* ─ */
#define BORDER_FG             240
#define BORDER_FOCUS_FG       33

/* --- status bar --- */
#define STATUS_BG             236
#define STATUS_FG             253
#define STATUS_ACTIVE_BG      33
#define STATUS_ACTIVE_FG      255

/* --- shell --- */
#define DEFAULT_SHELL         "/bin/sh"
#define DEFAULT_TERM          "xterm-256color"

/* --- color depth of the host --- */
/* Linux VT supports 16 indexed colors. Inside a graphical emulator: 256. */
#define HOST_COLORS           256

#endif
