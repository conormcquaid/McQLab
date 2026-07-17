/* Draws Untitled.bmp onto the onboard ST7789 LCD (/dev/fb1) and exits.
 * Invoked once by mcqlab at startup — see engine/main.c run_splash(). Not a
 * long-running process and not a systemd unit: nothing else may write to
 * fb1's text-console layer (see setup_ap.sh, which disables that binding),
 * so whatever this draws stays on screen until mcqlab itself draws over it.
 */
#include <fcntl.h>
#include <sys/mman.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

#define FB_DEV    "/dev/fb1"
#define BMP_PATH  "/opt/mcqlab/bin/Untitled.bmp"
#define FB_WIDTH  170
#define FB_HEIGHT 320

typedef struct __attribute__((packed)) {
    uint8_t  B;
    uint8_t  M;
    uint32_t filesize;
    uint16_t reserved1;
    uint16_t reserved2;
    uint32_t pixelOffset;
} BMFH;

static uint16_t *fb;

static inline void set_px(int x, int y, uint16_t rgb565) {
    fb[y * FB_WIDTH + x] = rgb565;
}

int main(void) {
    int fb_fd = open(FB_DEV, O_RDWR);
    if (fb_fd < 0) {
        perror("splash: open " FB_DEV);
        return 1;
    }

    fb = mmap(NULL, FB_WIDTH * FB_HEIGHT * sizeof(uint16_t),
              PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    close(fb_fd);
    if (fb == MAP_FAILED) {
        perror("splash: mmap " FB_DEV);
        return 1;
    }

    int bmp_fd = open(BMP_PATH, O_RDONLY);
    if (bmp_fd < 0) {
        perror("splash: open " BMP_PATH);
        return 1;
    }

    BMFH bmfh;
    if (read(bmp_fd, &bmfh, sizeof(bmfh)) != (ssize_t)sizeof(bmfh)) {
        fprintf(stderr, "splash: short read on BMP header\n");
        close(bmp_fd);
        return 1;
    }

    int npx = (bmfh.filesize - bmfh.pixelOffset) / 2;
    lseek(bmp_fd, bmfh.pixelOffset, SEEK_SET);

    uint16_t row[FB_WIDTH];
    for (int y = 0; y * FB_WIDTH < npx && y < FB_HEIGHT; y++) {
        if (read(bmp_fd, row, sizeof(row)) != (ssize_t)sizeof(row))
            break;
        for (int x = 0; x < FB_WIDTH; x++)
            set_px(x, y, row[x]);
    }

    close(bmp_fd);
    return 0;
}
