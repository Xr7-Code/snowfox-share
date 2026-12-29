/* QR code in the terminal: two modules per character cell (half blocks) */
#include <stdio.h>
#include <qrencode.h>

#include "share.h"

#define QUIET 3

static int dark(const QRcode *q, int x, int y) {
    if (x < 0 || y < 0 || x >= q->width || y >= q->width) return 0;
    return q->data[y * q->width + x] & 1;
}

int qr_print(const char *text) {
    QRcode *q = QRcode_encodeString8bit(text, 0, QR_ECLEVEL_M);
    if (!q) return -1;

    for (int y = -QUIET; y < q->width + QUIET; y += 2) {
        /* fixed black on white, so it scans on dark terminal themes too */
        fputs("  \033[38;5;16;48;5;231m", stdout);
        for (int x = -QUIET; x < q->width + QUIET; x++) {
            int top = dark(q, x, y), bottom = dark(q, x, y + 1);
            fputs(top && bottom ? "█" : top ? "▀" : bottom ? "▄" : " ", stdout);
        }
        fputs("\033[0m\n", stdout);
    }
    QRcode_free(q);
    return 0;
}
