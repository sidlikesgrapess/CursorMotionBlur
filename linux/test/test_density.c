// The speeds are cm/s on the main monitor: how many pixels a cm is on each output (overlay.c).
#include "../app/overlay.c"

static int fails;
static void Is(const char *what, double want)
{
    char name[32]; sscanf(what, "%31s", name);
    double got = Ov_PxPerCm(name);
    int ok = fabs(got - want) < 0.01;
    fails += !ok;
    printf("%s %s: %.2f px/cm\n", ok ? "ok  " : "FAIL", what, got);
}
static void Set(int k, const char *name, int w, int h, int mm, int x, double scale)
{
    outputs[k] = (Output){ .o = (void *)1, .w = w, .h = h, .mm = mm, .x = x, .scale = (int)ceil(scale), .logicalW = (int)lround(w / scale), .logicalH = (int)lround(h / scale) };
    strcpy(outputs[k].name, name);
}

int main(void)
{
    double fhd = 1920 / 34.4;
    Set(0, "eDP-1", 1920, 1080, 344, 0, 1);
    Is("eDP-1 alone", fhd);
    Set(1, "DP-1", 3840, 2160, 600, 1920, 2);
    Is("eDP-1 with a 4K screen at scale 2", fhd); Is("DP-1 at scale 2", 2 * fhd);
    outputs[0].x = 3840;
    Is("DP-1 at 0,0, but there is a built-in screen", 2 * fhd);
    Set(1, "DP-1", 2560, 1440, 600, 1920, 1.25);
    Is("DP-1 at scale 1.25", 1.25 * fhd);
    Set(0, "eDP-1", 2880, 1800, 302, 0, 1.5);
    Is("eDP-1 at 1.5", 2880 / 30.2); Is("DP-1 at 1.25, built-in at 1.5", 2880 / 30.2 * 1.25 / 1.5);
    outputs[0].mm = 0;   // as Windows does it: its scale tells the size
    Is("eDP-1 at 1.5 with no size known", 96 * 1.5 / 2.54); Is("DP-1 at 1.25 beside it", 96 * 1.25 / 2.54);
    Set(0, "HDMI-A-1", 1920, 1080, 530, 2048, 1); outputs[1].x = 0;
    Is("DP-1 at 0,0", 2560 / 60.0); Is("HDMI-A-1 beside it", 2560 / 60.0 / 1.25);
    outputs[1].logicalW = outputs[1].logicalH = outputs[0].logicalW = outputs[0].logicalH = 0; outputs[1].scale = 1;
    Is("HDMI-A-1 first, places unknown", 1920 / 53.0); Is("DP-1 second", 1920 / 53.0);
    memset(outputs, 0, sizeof outputs);
    Set(0, "HDMI-A-1", 1920, 1080, 1440, 0, 1); Is("HDMI-A-1 is a TV of 65 inches", 1920 / 144.0);
    Set(0, "HDMI-A-1", 1920, 1080, 16, 0, 1); Is("HDMI-A-1 says 16 mm: not believed", 96 / 2.54);
    Is("DP-9 unknown", 0);
    puts(fails ? "failures" : "all good");
    return fails != 0;
}
