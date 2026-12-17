/* Host test server for libvncserver patch 0003 (RealVNC JPEG encoding 21).
 * 320x240 RGBX framebuffer (orinvnc's layout: R at shift 0, B at 16) with a deterministic pattern.
 * Every 200 ms two separate 40x30 rects change, so incremental updates carry 2 rects. */
#include <rfb/rfb.h>
#include <unistd.h>

#define W 320
#define H 240

static unsigned char fb[W * H * 4];
static int frame;

static void paint(int x0, int y0, int w, int h) {
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++) {
            unsigned char *p = fb + (y * W + x) * 4;
            p[0] = (unsigned char)(x * 255 / W);
            p[1] = (unsigned char)(y * 255 / H);
            p[2] = (unsigned char)((x + y + frame * 16) & 0xff);
            p[3] = 0;
        }
}

int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 5999;
    rfbScreenInfoPtr s = rfbGetScreen(NULL, NULL, W, H, 8, 3, 4);
    s->serverFormat.redShift = 0;
    s->serverFormat.greenShift = 8;
    s->serverFormat.blueShift = 16;
    s->frameBuffer = (char *)fb;
    s->port = port;
    s->ipv6port = 0;
    s->listenInterface = htonl(INADDR_LOOPBACK);
    s->deferUpdateTime = 0;
    s->cursor = NULL;  /* no default arrow drawn into the picture (clients here don't ask for cursor shapes) */
    paint(0, 0, W, H);
    rfbInitServer(s);
    rfbRunEventLoop(s, 10000, TRUE);
    for (;;) {
        usleep(200000);
        frame++;
        paint(10, 10, 40, 30);
        paint(200, 150, 40, 30);
        rfbMarkRectAsModified(s, 10, 10, 50, 40);
        rfbMarkRectAsModified(s, 200, 150, 240, 180);
    }
}
