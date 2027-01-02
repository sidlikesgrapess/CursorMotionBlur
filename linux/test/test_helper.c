// Live test of cursor.c and helper.c on the real hardware cursor: run it in a desktop session, with the cursor showing.
// The helper comes from HELPER_PATH, or CMB_HELPER. A second helper, the witness, looks at what the screen's buffer really holds.
#include "../app/cursor.c"
double Ov_PxPerCm(const char *output) { (void)output; return 0; }

static int fails, wsock;
static HelperShared *seen;
#define CHECK(c, ...) do { int ok_ = (c); fails += !ok_; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static void witness_start(void)
{
    int s = sock, m = shmFd; pid_t h = helper;
    sock = -1; shmFd = memfd_create("witness", MFD_CLOEXEC);
    if (ftruncate(shmFd, sizeof *seen)) exit(2);
    seen = mmap(NULL, sizeof *seen, PROT_READ | PROT_WRITE, MAP_SHARED, shmFd, 0);
    if (!helper_start()) exit(2);
    wsock = sock;
    sock = s; shmFd = m; helper = h;
}

static int look(uint32_t fb)
{
    HelperMsg m = { HELPER_READ, fb }; HelperReply a = { -1 };
    if (send(wsock, &m, sizeof m, 0) != sizeof m || recv(wsock, &a, sizeof a, 0) != sizeof a) return -1;
    return a.err;
}

static uint32_t first[HELPER_MAX * HELPER_MAX];
static int same(uint32_t fb) { return !look(fb) && !memcmp(first, seen->px, (size_t)seen->w * seen->h * 4); }
static int blank_now(uint32_t fb) { return !look(fb) && seen->x1 == 0; }
static void ms(int n) { usleep(n * 1000); }

int main(void)
{
    char err[200];
    CurState s;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!Cur_Open(err, sizeof err)) { printf("%s\n", err); return 2; }
    for (int i = 0; i < 300 && (!Cur_Poll(&s) || !s.visible); i++) ms(10);
    if (!s.visible) { printf("skipped: no hardware cursor is showing\n"); return 77; }
    printf("cursor at %d,%d on %s %dx%d@%d, %d mm wide\n", s.x, s.y, s.output, s.modeW, s.modeH, s.hz, s.mmW);
    witness_start();
    int e = look(s.fb);
    if (e) { printf("FAIL the helper can't read the picture: %s\n", strerror(e)); return 1; }
    memcpy(first, seen->px, sizeof first);

    const Sprite *p = Cur_Picture(&s, 2);
    CHECK(p && p->w == seen->x1 - seen->x0 && p->h == seen->y1 - seen->y0, "picture %dx%d, corner at %d,%d", p ? p->w : 0, p ? p->h : 0, seen->x0, seen->y0);
    if (!p) return 1;
    int eq = 1;
    for (int y = 0; y < p->h; y++) eq &= !memcmp(p->px + y * p->w, first + (seen->y0 + y) * seen->w + seen->x0, (size_t)p->w * 4);
    CHECK(eq, "the picture is what the screen holds");

    Cur_Hide(1); ms(5);
    CHECK(blank_now(s.fb), "hidden");
    for (int i = 0; i < 10; i++) { ms(40); Cur_Tick(); }
    CHECK(blank_now(s.fb), "still hidden after 400 ms of ticks");
    Cur_Hide(0); ms(5);
    CHECK(same(s.fb), "shown again, identical");

    Cur_Hide(1); ms(5);
    int b = blank_now(s.fb); ms(HELPER_LEASE_MS + 30);
    CHECK(b && same(s.fb), "engine frozen: back by itself");
    hiding = 0;

    pid_t kid = fork();
    if (!kid) { sock = -1; helper = 0; picFb = 0; Cur_Picture(&s, 2); Cur_Hide(1); for (;;) { ms(20); Cur_Tick(); } }
    ms(60); b = blank_now(s.fb);
    kill(kid, SIGKILL); waitpid(kid, NULL, 0); ms(20);
    CHECK(b && same(s.fb), "engine killed: back by itself");

    picFb = 0; Cur_Picture(&s, 2);
    Cur_Hide(1); ms(5);
    kill(helper, SIGKILL); ms(5);
    b = blank_now(s.fb);
    Cur_Tick();
    p = Cur_Picture(&s, 2); ms(5);
    CHECK(b && p && same(s.fb), "helper killed: the next one repairs it");
    Cur_Hide(1); ms(5); b = blank_now(s.fb); Cur_Hide(0); ms(5);
    CHECK(b && same(s.fb), "and works on");

    Cur_Hide(1); ms(5);
    kill(helper, SIGTERM); ms(20);
    CHECK(same(s.fb), "helper asked to quit: puts it back first");
    Cur_Tick();

    // the moment of showing it again is the bad one for the helper to die or hang
    picFb = 0; Cur_Picture(&s, 2);
    Cur_Hide(1); ms(5); b = blank_now(s.fb);
    kill(helper, SIGKILL); ms(2); Cur_Hide(0); ms(5);
    CHECK(b && same(s.fb), "helper killed just before showing: back");
    picFb = 0; Cur_Picture(&s, 2);
    Cur_Hide(1); ms(5); b = blank_now(s.fb);
    kill(helper, SIGSTOP); ms(2); Cur_Hide(0); ms(5);
    CHECK(b && same(s.fb), "helper frozen just before showing: back");
    picFb = 0; Cur_Picture(&s, 2); Cur_Hide(1); ms(5); Cur_Idle(); Cur_Hide(0); ms(5);
    CHECK(same(s.fb), "going to rest while hidden: back");
    struct timespec t0, t1; double worst = 0;
    for (int i = 0; i < 20; i++)
    {
        picFb = 0; clock_gettime(CLOCK_MONOTONIC, &t0); Cur_Picture(&s, 2); clock_gettime(CLOCK_MONOTONIC, &t1);
        double d = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6; if (d > worst) worst = d;
    }
    printf("     reading a new picture takes %.2f ms at worst\n", worst);

    uint32_t other = 0;
    drmModePlaneRes *r = drmModeGetPlaneResources(card);
    for (uint32_t i = 0; r && i < r->count_planes; i++)
    {
        drmModePlane *q = drmModeGetPlane(card, r->planes[i]);
        if (q && q->fb_id && q->fb_id != s.fb) other = q->fb_id;
        if (q) drmModeFreePlane(q);
    }
    CHECK(other && look(other) == ENOENT, "a window's framebuffer (%u) is refused", other);
    CHECK(look(999999) == ENOENT, "an unknown framebuffer is refused");

    CurState n;
    Cur_Poll(&n);
    if (n.fb != s.fb) printf("note: the cursor changed shape during the test, so failures above may be from that\n");
    Cur_Close();
    CHECK(same(s.fb), "left as it was");
    printf(fails ? "%d failures\n" : "all good\n", fails);
    return fails != 0;
}
