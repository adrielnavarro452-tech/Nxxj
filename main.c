/* LOW TIDE - original first-person escape game for PSP.
   Find 3 fuses in a flooded pump station, reach the lift, avoid the Diver. */
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspdebug.h>
#include <pspaudio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

PSP_MODULE_INFO("LowTide", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

static int running = 1;
static int exit_cb(int a, int b, void *c) { running = 0; return 0; }
static int cb_thread(SceSize s, void *p) {
    sceKernelRegisterExitCallback(sceKernelCreateCallback("exit", exit_cb, NULL));
    sceKernelSleepThreadCB();
    return 0;
}

#define W 16
static const char *maps[3][W] = {{
    "################",
    "#......#......H#",
    "#.####.#.#####.#",
    "#.#..........#.#",
    "#.#.##.##.##.#.#",
    "#....#....#....#",
    "###.##.##.##.###",
    "#......##......#",
    "#.####....####.#",
    "#.#....##....#.#",
    "#H.............#",
    "#.#..........#.#",
    "#.####.##.####.#",
    "#......##......#",
    "#.####....####.#",
    "#######X########"
},{"################","#....#....#...H#","#.##.#.##.#.##.#","#.#....#.......#","#.#.##.#.###.#.#","#...#H...#...#.#","###.####.#.###.#","#........#.....#","#.######...###.#","#.#H...#...#...#","#.#.##.#.#.#.###","#...##...#.....#","#.#....#...##..#","#.####.###.##..#","#H.............#","#######X########"},{"################","#..............#","#.##.##..##.##.#","#.#H..#..#..H#.#","#.#.#.#..#.#.#.#","#...#......#...#","###.###..###.###","#.......H......#","###.###..###.###","#...#......#...#","#.#.#.#..#.#.#.#","#.#H..#..#..H#.#","#.##.##..##.##.#","#..............#","#.####....####.#","#######X########"}};
static const char **map;
static int level, hidden, seen_timer, frame;
static volatile int snd_pickup, danger;

typedef struct { float x, y; int live; } Thing;
static Thing fuse[3], diver;
static float px, py, pa, stamina, zbuf[480];
static int got, state, tx, ty; /* state: 0 title, 1 play, 2 caught, 3 escaped */
static unsigned *fb;

static int wall(float x, float y) {
    char c = map[(int)y][(int)x];
    return c == '#' || (c == 'X' && got < 3);
}
static unsigned rgb(int r, int g, int b, float s) {
    return 0xFF000000u | ((int)(b * s) << 16) | ((int)(g * s) << 8) | (int)(r * s);
}

static void reset(void) {
    map = (const char **)maps[level];
    hidden = seen_timer = 0;
    px = 1.5f; py = 1.5f; pa = 0; stamina = 1; got = 0; tx = 13; ty = 13;
    fuse[0] = (Thing){14.5f, 1.5f, 1};
    fuse[1] = (Thing){1.5f, 13.5f, 1};
    fuse[2] = (Thing){9.5f, 9.5f, 1};
    diver = (Thing){14.5f, 13.5f, 1};
}

/* Breadth-first search: move the Diver one cell closer to (gx,gy). */
static void chase(int gx, int gy, float speed) {
    int dist[W * W], q[W * W], head = 0, tail = 0, i;
    static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
    int cx = (int)diver.x, cy = (int)diver.y;
    memset(dist, -1, sizeof dist);
    dist[gy * W + gx] = 0; q[tail++] = gy * W + gx;
    while (head < tail) {
        int c = q[head++];
        for (i = 0; i < 4; i++) {
            int x = c % W + dx[i], y = c / W + dy[i];
            if (map[y][x] == '#' || map[y][x] == 'X' || dist[y * W + x] >= 0) continue;
            dist[y * W + x] = dist[c] + 1; q[tail++] = y * W + x;
        }
    }
    float wx = cx + .5f, wy = cy + .5f;
    if (dist[cy * W + cx] > 0)
        for (i = 0; i < 4; i++)
            if (dist[(cy + dy[i]) * W + cx + dx[i]] == dist[cy * W + cx] - 1) {
                /* centre on the current cell before turning a corner */
                if ((dx[i] && fabsf(diver.y - wy) < .05f) ||
                    (dy[i] && fabsf(diver.x - wx) < .05f)) { wx += dx[i]; wy += dy[i]; }
                break;
            }
    float ex = wx - diver.x, ey = wy - diver.y, d = sqrtf(ex * ex + ey * ey);
    if (d > speed) { diver.x += ex / d * speed; diver.y += ey / d * speed; }
    else { diver.x = wx; diver.y = wy; }
}

static int sees_player(void) {
    float ex = px - diver.x, ey = py - diver.y, d = sqrtf(ex * ex + ey * ey), t;
    if (hidden || d > 5 + level) return 0;
    for (t = 0; t < d; t += .1f)
        if (wall(diver.x + ex / d * t, diver.y + ey / d * t)) return 0;
    return 1;
}

static void update(SceCtrlData *pad) {
    float turn = 0, fwd = 0, side = 0, ax = (pad->Lx - 128) / 128.0f, ay = (pad->Ly - 128) / 128.0f;
    int i, run;
    if (pad->Buttons & PSP_CTRL_LEFT) turn -= 1;
    if (pad->Buttons & PSP_CTRL_RIGHT) turn += 1;
    if (pad->Buttons & PSP_CTRL_UP) fwd += 1;
    if (pad->Buttons & PSP_CTRL_DOWN) fwd -= 1;
    if (pad->Buttons & PSP_CTRL_LTRIGGER) side -= 1;
    if (fabsf(ax) > .25f) turn += ax;
    if (fabsf(ay) > .25f) fwd -= ay;
    if (pad->Buttons & PSP_CTRL_SQUARE) side += 1;

    run = (pad->Buttons & PSP_CTRL_RTRIGGER) && stamina > 0 && fwd > 0;
    stamina += run ? -.008f : .003f;
    if (stamina > 1) stamina = 1;
    pa += turn * .05f;
    hidden = (pad->Buttons & PSP_CTRL_CROSS) && map[(int)py][(int)px] == 'H';
    if (hidden) fwd = side = 0, run = 0;
    float sp = run ? .075f : .04f;
    float mx = (cosf(pa) * fwd - sinf(pa) * side) * sp;
    float my = (sinf(pa) * fwd + cosf(pa) * side) * sp;
    if (!wall(px + mx + (mx > 0 ? .2f : -.2f), py)) px += mx;
    if (!wall(px, py + my + (my > 0 ? .2f : -.2f))) py += my;

    for (i = 0; i < 3; i++)
        if (fuse[i].live && hypotf(px - fuse[i].x, py - fuse[i].y) < .5f) { fuse[i].live = 0; got++; snd_pickup = 12; }

    /* The Diver heads for where it last saw or heard you, else patrols. */
    int seen = sees_player();
    if (seen) seen_timer = 45; else if (seen_timer) seen_timer--;
    if (seen || run) { tx = (int)px; ty = (int)py; }
    else if ((int)diver.x == tx && (int)diver.y == ty) {
        do { tx = rand() % W; ty = rand() % W; } while (map[ty][tx] != '.');
    }
    chase(tx, ty, (seen ? .042f + got * .003f : .023f) + level * .003f);

    float dd = hypotf(px - diver.x, py - diver.y);
    danger = dd < 6 ? (int)(6 - dd) + 1 : 0;
    if (dd < .45f && (!hidden || seen_timer)) state = 2;
    if (map[(int)py][(int)px] == 'X') state = level < 2 ? 4 : 3;
}

static void sprite(Thing *t, int monster) {
    float ex = t->x - px, ey = t->y - py;
    float z = ex * cosf(pa) + ey * sinf(pa), s = ey * cosf(pa) - ex * sinf(pa);
    if (!t->live || z < .2f) return;
    int h = (int)(360 / z), cx = 240 + (int)(s / z * 360);
    int wd = monster ? h / 2 : h / 8, top = monster ? 136 - h * 2 / 5 : 136 + h / 4;
    int ht = monster ? h * 9 / 10 : h / 5, x, y;
    float light = 1.0f / (1 + z * .25f);
    for (x = cx - wd / 2; x < cx + wd / 2; x++) {
        if (x < 0 || x >= 480 || z >= zbuf[x]) continue;
        float u = (x - cx) / (float)(wd / 2 + 1);
        for (y = top < 0 ? 0 : top; y < top + ht && y < 272; y++) {
            float v = (y - top) / (float)ht;
            unsigned c;
            if (!monster) c = rgb(255, 200, 40, 1);
            else if (v < .3f) { /* round brass helmet with one lit porthole */
                float hv = (v - .15f) / .15f;
                if (u * u * 3 + hv * hv > 1) continue;
                c = (u * u * 30 + hv * hv * 6 < 1) ? rgb(140, 255, 190, 1) : rgb(170, 120, 50, light);
            } else {
                if (v > .72f && fabsf(u) < .18f) continue;
                c = rgb(50, 80, 75, light);
            }
            fb[y * 512 + x] = c;
        }
    }
}

static void render(void) {
    int x, y, i;
    for (y = 0; y < 272; y++) {
        float s = fabsf(y - 136.0f) / 136.0f;
        unsigned c = y < 136 ? rgb(25, 30, 35, s) : rgb(20, 60, 70, s);
        for (x = 0; x < 480; x++) fb[y * 512 + x] = c;
    }
    if (map[(int)py][(int)px] == 'H' && !hidden)
        for (y = 236; y < 244; y++)
            for (x = 200; x < 280; x++) fb[y * 512 + x] = 0xFF40C060;
    for (x = 0; x < 480; x++) {
        float off = atanf((x - 240) / 360.0f), a = pa + off, t = 0, rx = px, ry = py, ca = cosf(a), sa = sinf(a);
        while (!wall(rx, ry) && map[(int)ry][(int)rx] != 'X') { t += .02f; rx = px + ca * t; ry = py + sa * t; }
        zbuf[x] = t * cosf(off);
        int h = (int)(360 / (zbuf[x] + .01f)), top = 136 - h / 2;
        float light = 1.0f / (1 + t * .3f);
        float fx = rx - floorf(rx), fy = ry - floorf(ry);
        float u = (fx < .03f || fx > .97f) ? fy : fx;
        int door = map[(int)ry][(int)rx] == 'X';
        for (y = top < 0 ? 0 : top; y < top + h && y < 272; y++) {
            int row = (y - top) * 6 / h;
            int seam = ((y - top) * 48 / h) % 8 == 0 || (int)(u * 24 + (row & 1) * 6) % 12 == 0;
            float l = seam ? light * .5f : light;
            fb[y * 512 + x] = door ? rgb(200, 60, 40, l) : rgb(80, 120, 110, l);
        }
    }
    /* far sprites first */
    Thing *order[4] = {&fuse[0], &fuse[1], &fuse[2], &diver};
    for (i = 0; i < 4; i++)
        for (x = i + 1; x < 4; x++)
            if (hypotf(order[x]->x - px, order[x]->y - py) > hypotf(order[i]->x - px, order[i]->y - py)) {
                Thing *tmp = order[i]; order[i] = order[x]; order[x] = tmp;
            }
    for (i = 0; i < 4; i++) sprite(order[i], order[i] == &diver);
    if (hidden)
        for (y = 0; y < 272; y++)
            for (x = 0; x < 480; x++)
                if (x % 60 > 12 || y < 60 || y > 200) fb[y * 512 + x] = 0xFF101418;
    for (y = 258; y < 264; y++)
        for (x = 10; x < 10 + (int)(stamina * 100); x++) fb[y * 512 + x] = 0xFF80E0E0;
}

static int audio_thread(SceSize s, void *p) {
    static short buf[1024 * 2];
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, 1024, PSP_AUDIO_FORMAT_STEREO), t = 0, i;
    if (ch < 0) return 0;
    while (running) {
        int d = state == 1 ? danger : 0;
        for (i = 0; i < 1024; i++, t++) {
            int v = ((t / 400) & 1) ? 500 : -500; /* 55 Hz pump hum */
            int beat = 44100 - d * 5000;          /* heartbeat quickens */
            if (d && (t % beat < 2500 || (t % beat > 6000 && t % beat < 8000)))
                v += ((t / 300) & 1) ? 6000 : -6000;
            if (snd_pickup) v += ((t / 25) & 1) ? 3000 : -3000;
            buf[i * 2] = buf[i * 2 + 1] = v;
        }
        if (snd_pickup) snd_pickup--;
        sceAudioOutputPannedBlocking(ch, 0x6000, 0x6000, buf);
    }
    sceAudioChRelease(ch);
    return 0;
}

static void text(int col, int row, const char *s) {
    pspDebugScreenSetXY(col, row);
    pspDebugScreenPuts(s);
}

int main(void) {
    int th = sceKernelCreateThread("cb", cb_thread, 0x11, 0x1000, 0, 0);
    if (th >= 0) sceKernelStartThread(th, 0, 0);
    pspDebugScreenInit();
    pspDebugScreenEnableBackColor(0);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    reset();
    int au = sceKernelCreateThread("audio", audio_thread, 0x12, 0x2000, PSP_THREAD_ATTR_USER, 0);
    if (au >= 0) sceKernelStartThread(au, 0, 0);
    int page = 0;
    SceCtrlData pad;
    unsigned prev = 0;
    while (running) {
        sceCtrlReadBufferPositive(&pad, 1);
        unsigned press = pad.Buttons & ~prev;
        prev = pad.Buttons;
        frame++;
        if (state == 1) { if (press & PSP_CTRL_START) state = 5; else update(&pad); }
        else if (press & PSP_CTRL_START) {
            if (state != 5) {
                if (state == 4) level++;
                if (state == 3 || state == 0) level = 0;
                reset();
            }
            state = 1;
        }

        int off = page * 512 * 272 * 4;
        fb = (unsigned *)(0x44000000 + off);
        render();
        pspDebugScreenSetOffset(off);
        if (state == 1) {
            char hud[] = "FLOOR 1/3  FUSES 0/3";
            hud[6] += level; hud[17] += got;
            text(1, 1, hud);
            if (got == 3) text(1, 2, "THE LIFT HAS POWER");
            if (map[(int)py][(int)px] == 'H') text(27, 28, "HOLD X TO HIDE");
        } else if (state == 0) {
            text(27, 8, "L O W   T I D E");
            text(12, 12, "The pumps stopped at midnight. The sea is coming in.");
            text(12, 14, "Power the lift on three floors and get to the surface.");
            text(12, 16, "Something in a diving helmet is still on shift.");
            text(10, 20, "D-pad/stick move  L/Square strafe  R run (loud)  X hide");
            text(28, 24, "PRESS START");
        } else {
            text(24, 12, state == 2 ? "THE DIVER FOUND YOU" : state == 3 ? "YOU REACHED THE SURFACE" :
                         state == 4 ? "THE LIFT CLIMBS..." : "PAUSED");
            if (state == 3) text(14, 15, "Behind you, the lift is already going back down.");
            text(28, 20, "PRESS START");
        }
        sceDisplayWaitVblankStart();
        sceDisplaySetFrameBuf((void *)(0x44000000 + off), 512, PSP_DISPLAY_PIXEL_FORMAT_8888, PSP_DISPLAY_SETBUF_NEXTFRAME);
        page ^= 1;
    }
    sceKernelExitGame();
    return 0;
}
