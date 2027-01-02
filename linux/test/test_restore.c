// The real cursor must come back, with its right picture, whatever happens: cursor.c against helper_sim.c.
//   test_restore <path of helper_sim>
#include "../app/cursor.c"
double Ov_PxPerCm(const char *output) { (void)output; return 0; }

static uint32_t arrow[4096], text[4096], hand[4096], tiny[4096], full[4096], none[4096], now_[4096];
static int fails;
#define CHECK(c, ...) do { int ok_ = (c); fails += !ok_; printf("%s ", ok_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); } while (0)

static void ms(int n) { usleep(n * 1000); }
static void put(int fb, const uint32_t *p)
{
    char n[16]; snprintf(n, 16, "fb%d", fb);
    int f = open(n, O_CREAT | O_RDWR, 0600);
    if (pwrite(f, p, sizeof arrow, 0) < 0) perror(n);
    close(f);
}
static int holds(int fb, const uint32_t *p)
{
    char n[16]; snprintf(n, 16, "fb%d", fb);
    int f = open(n, O_RDONLY);
    if (pread(f, now_, sizeof now_, 0) < 0) perror(n);
    close(f);
    return !memcmp(now_, p, sizeof now_);
}
static CurState s = { .visible = 1 };
static void show(int fb) { FILE *f = fopen("shown.t", "w"); fprintf(f, "%d", fb); fclose(f); rename("shown.t", "shown"); s.fb = (uint32_t)fb; }
static void rect(uint32_t *p, int x0, int y0, int x1, int y1, uint32_t c) { for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) p[y * 64 + x] = c; }
static void fresh(void)
{
    if (sock >= 0) helper_stop();
    if (!shared) { shmFd = memfd_create("t", MFD_CLOEXEC); if (ftruncate(shmFd, sizeof *shared)) exit(2); shared = mmap(NULL, sizeof *shared, PROT_READ | PROT_WRITE, MAP_SHARED, shmFd, 0); }
    memset(shared, 0, sizeof *shared);
    strcpy(cardPath, "/dev/dri/card9");
    picFb = owed = 0; hiding = 0; sure = 1;
    put(1, arrow); put(2, text); show(1);
}

int main(int argc, char **argv)
{
    char dir[] = "/tmp/cmb-restore-XXXXXX", *exe = argc > 1 ? realpath(argv[1], NULL) : NULL;
    if (!exe || !mkdtemp(dir) || chdir(dir)) return 2;
    setenv("CMB_HELPER", exe, 1);
    rect(arrow, 0, 0, 12, 19, 0xffaaaaaa); rect(text, 4, 0, 8, 20, 0xffbbbbbb); rect(hand, 2, 0, 20, 24, 0xffcccccc);
    rect(tiny, 0, 0, 16, 16, 0xffeeeeee); rect(full, 0, 0, 64, 64, 0xffeeeeee);

    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20);
    CHECK(holds(1, none), "hidden"); Cur_Hide(0);
    CHECK(holds(1, arrow), "shown again at once");

    fresh(); Cur_Picture(&s, 1); Cur_Idle(); put(1, hand);   // two changes at rest: the same buffer, another picture
    setvbuf(stdout, NULL, _IOLBF, 0);
    const Sprite *p = Cur_Picture(&s, 1);
    CHECK(p && p->w == 18 && p->h == 24, "a buffer used again: the new picture is seen");
    for (int i = 0; i < 2; i++)
    {
        int px = i ? 64 : 16;
        Cur_Idle(); put(1, i ? full : tiny); p = Cur_Picture(&s, 2);
        CHECK(p && p->w == px && p->h == px && p->hx == 0 && p->hy == 0, "a cursor of %d px, whatever the cursor size and the scale: its picture is as large", px);
    }
    Cur_Idle(); put(1, hand); Cur_Picture(&s, 1);
    put(1, arrow); Cur_Hide(1); ms(20);
    CHECK(holds(1, none), "changed under us: all of it is hidden"); Cur_Hide(0);
    CHECK(holds(1, arrow), "and the right picture comes back");
    Cur_Idle(); put(1, none);
    CHECK(!Cur_Picture(&s, 1), "a cursor its app made invisible: no picture"); Cur_Hide(1); ms(20); Cur_Hide(0);
    CHECK(holds(1, none), "and it stays invisible");

    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20); put(2, hand); show(2); Cur_Picture(&s, 1); ms(20);
    CHECK(holds(1, arrow) && holds(2, none), "changes shape while hidden: the new one is hidden too"); Cur_Hide(0);
    CHECK(holds(2, hand), "and the new one comes back");
    Cur_Picture(&s, 1); Cur_Hide(1); ms(20); put(2, arrow); Cur_Hide(0);
    CHECK(holds(2, arrow), "the desktop draws a new picture while hidden: left alone");

    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20);
    static uint32_t far[4096]; rect(far, 40, 40, 60, 60, 0xffdddddd); put(1, far); Cur_Hide(0); ms(5);
    CHECK(holds(1, far), "a new picture beside the old one: left alone");
    fresh(); Cur_Picture(&s, 1); put(1, hand); Cur_Hide(1); ms(20); p = Cur_Picture(&s, 1);
    CHECK(p && p->w == 18 && p->h == 24, "a change that was missed: seen on hiding"); Cur_Hide(0);
    for (int i = 0; i < 3; i++)
    {
        if (!i) fresh();
        Cur_Picture(&s, 1); Cur_Hide(1); ms(20); kill(helper, SIGKILL); ms(20); Cur_Tick(); Cur_Hide(0); ms(5);
        CHECK(holds(1, arrow), "helper killed again and again: back (%d)", i + 1);
    }

    for (int sig = 0; sig < 2; sig++)
    {
        const char *how = sig ? "frozen" : "killed";
        fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20); kill(helper, sig ? SIGSTOP : SIGKILL); ms(20); Cur_Hide(0); ms(5);
        CHECK(holds(1, arrow), "helper %s, then shown: back", how);
        fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20); kill(helper, sig ? SIGSTOP : SIGKILL); ms(20); Cur_Close(); ms(5);
        CHECK(holds(1, arrow), "helper %s, then the engine quits: back", how);
    }
    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20); kill(helper, SIGKILL); ms(20); Cur_Tick(); Cur_Hide(0); ms(5);
    CHECK(holds(1, arrow), "helper killed, noticed while hidden, then nothing more is looked at: back");
    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(HELPER_LEASE_MS + 50);
    CHECK(holds(1, arrow), "engine frozen: back");
    for (int i = 0; i < 2; i++) { Cur_Hide(1); Cur_Tick(); ms(20); CHECK(holds(1, none), "it goes on after %s: hidden again", i ? "another stall" : "a stall"); ms(130); }
    CHECK(holds(1, arrow), "frozen for good: back, and not a blank picture"); Cur_Tick(); ms(20); Cur_Hide(0);
    CHECK(holds(1, arrow), "slow again: back at once when shown");
    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(HELPER_LEASE_MS + 50); put(1, hand); Cur_Tick(); ms(20); Cur_Tick(); ms(20);
    CHECK(holds(1, none), "another picture came during the stall: hidden"); Cur_Hide(0);
    CHECK(holds(1, hand), "and that one comes back");
    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20);   // both die; the next engine finds the shared picture
    kill(helper, SIGKILL); waitpid(helper, NULL, 0); close(sock); sock = -1; helper = 0; picFb = 0; hiding = 0;
    CHECK(holds(1, none), "engine and helper killed together: blank"); owed = shared->hidden ? shared->fb : 0; Cur_Picture(&s, 1);
    CHECK(holds(1, arrow), "until the next engine starts");

    fresh(); Cur_Picture(&s, 1); Cur_Hide(1); ms(20); close(open("away", O_CREAT | O_RDWR, 0600)); Cur_Tick(); ms(30);
    CHECK(holds(1, arrow), "another user takes the screen: back, and let go");
    HelperMsg m = { HELPER_HIDE, 0 }; if (sock >= 0) send(sock, &m, sizeof m, MSG_NOSIGNAL); ms(20);
    CHECK(holds(1, arrow), "and nothing more is done to it");
    remove("away"); remove("fb1"); remove("fb2"); remove("shown");
    if (chdir("/") || rmdir(dir)) perror(dir);
    free(exe); free(spritePx);
    printf(fails ? "%d failures\n" : "all good\n", fails);
    return fails != 0;
}
