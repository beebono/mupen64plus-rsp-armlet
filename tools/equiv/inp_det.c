/*
 * Test-only input plugin for the equivalence runs: a pad script keyed on the number of controller polls, not on time, so two
 * runs of a deterministic emulator (Core[RandomizeInterrupt]=False) see the same input at the same emulated moment.
 * INP_DET_IDLE=1 gives an idle pad. No pak (a pak prompt would depend on saves).
 * INP_DET_SCRIPT=<file> replaces the built-in script (a game whose menus need more than START and A): lines `FROM TO [%PERIOD LO HI] KEY...`, the keys held for the polls FROM <= n < TO
 * (with %: only while LO <= n mod PERIOD < HI); keys A B Z START L R DU DD DL DR CU CD CL CR X=<n> Y=<n>. Later lines add to earlier ones.
 *
 * Copyright (C) 2026 arMLEt contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define M64P_PLUGIN_PROTOTYPES 1
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m64p_common.h"
#include "m64p_plugin.h"
#include "m64p_types.h"

static CONTROL *l_ctl;
static unsigned l_polls;
static int l_idle;
static struct { unsigned from, to, per, lo, hi, value; } l_script[256];
static unsigned l_nscript;
static int l_scripted;

static void script_load(const char *path)
{
    static const struct { const char *n; unsigned bit; } keys[] = { { "DR", 0 }, { "DL", 1 }, { "DD", 2 }, { "DU", 3 }, { "START", 4 }, { "Z", 5 }, { "B", 6 }, { "A", 7 },
        { "CR", 8 }, { "CL", 9 }, { "CD", 10 }, { "CU", 11 }, { "R", 12 }, { "L", 13 } };
    char line[512];
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    l_scripted = 1;
    while (fgets(line, sizeof(line), f) && l_nscript < 256) {
        char *tok = strtok(line, " \t\r\n");
        unsigned n = 0, k;
        if (!tok || *tok == '#')
            continue;
        memset(&l_script[l_nscript], 0, sizeof(l_script[0]));
        for (; tok; tok = strtok(NULL, " \t\r\n"), n++) {
            if (n == 0) l_script[l_nscript].from = (unsigned)strtoul(tok, NULL, 0);
            else if (n == 1) l_script[l_nscript].to = (unsigned)strtoul(tok, NULL, 0);
            else if (*tok == '%') {
                l_script[l_nscript].per = (unsigned)strtoul(tok + 1, NULL, 0);
                if ((tok = strtok(NULL, " \t\r\n"))) l_script[l_nscript].lo = (unsigned)strtoul(tok, NULL, 0);
                if (tok && (tok = strtok(NULL, " \t\r\n"))) l_script[l_nscript].hi = (unsigned)strtoul(tok, NULL, 0);
                if (!tok) break;
            } else if (tok[0] == 'X' && tok[1] == '=') l_script[l_nscript].value |= ((unsigned)atoi(tok + 2) & 0xff) << 16;
            else if (tok[0] == 'Y' && tok[1] == '=') l_script[l_nscript].value |= ((unsigned)atoi(tok + 2) & 0xff) << 24;
            else for (k = 0; k < sizeof(keys) / sizeof(keys[0]); k++)
                if (!strcmp(tok, keys[k].n)) l_script[l_nscript].value |= 1u << keys[k].bit;
        }
        l_nscript++;
    }
    fclose(f);
}

EXPORT m64p_error CALL PluginStartup(m64p_dynlib_handle h, void *c, void (*d)(void *, int, const char *))
{
    l_idle = getenv("INP_DET_IDLE") != NULL;
    if (getenv("INP_DET_SCRIPT"))
        script_load(getenv("INP_DET_SCRIPT"));
    return M64ERR_SUCCESS;
}
EXPORT m64p_error CALL PluginShutdown(void) { return M64ERR_SUCCESS; }
EXPORT m64p_error CALL PluginGetVersion(m64p_plugin_type *t, int *v, int *a, const char **name, int *caps)
{
    if (t) *t = M64PLUGIN_INPUT;
    if (v) *v = 0x010000;
    if (a) *a = 0x020100;
    if (name) *name = "deterministic scripted input (test)";
    if (caps) *caps = 0;
    return M64ERR_SUCCESS;
}
EXPORT int CALL RomOpen(void) { return 1; }
EXPORT void CALL RomClosed(void) {}
EXPORT void CALL InitiateControllers(CONTROL_INFO ci)
{
    l_ctl = ci.Controls;
    l_ctl[0].Present = 1;
    l_ctl[0].RawData = 0;
    l_ctl[0].Plugin = PLUGIN_NONE;
}

/* polls 0-359 idle (boot); to 1559 START and A pulses, 45 polls apart, alternating (title screens, menus, prompts);
 * after that the stick held up with A, B and Z taps (walk around, jump, attack) */
EXPORT void CALL GetKeys(int c, BUTTONS *k)
{
    unsigned n;
    k->Value = 0;
    if (c != 0 || l_idle)
        return;
    n = l_polls++;
    if (l_scripted) {
        unsigned i;
        for (i = 0; i < l_nscript; i++)
            if (n >= l_script[i].from && n < l_script[i].to && (!l_script[i].per || (n % l_script[i].per >= l_script[i].lo && n % l_script[i].per < l_script[i].hi)))
                k->Value |= l_script[i].value;
        return;
    }
    if (n < 360)
        return;
    if (n < 1560) {
        unsigned ph = (n - 360) % 90;
        if (ph < 3)
            k->START_BUTTON = 1;
        else if (ph >= 45 && ph < 48)
            k->A_BUTTON = 1;
        return;
    }
    k->Y_AXIS = 80;
    if (n % 30 < 3)
        k->A_BUTTON = 1;
    if (n % 180 < 3)
        k->B_BUTTON = 1;
    if (n % 240 >= 120 && n % 240 < 125)
        k->Z_TRIG = 1;
}
EXPORT void CALL ControllerCommand(int c, unsigned char *cmd) {}
EXPORT void CALL ReadController(int c, unsigned char *cmd) {}
EXPORT void CALL SDL_KeyDown(int k, int s) {}
EXPORT void CALL SDL_KeyUp(int k, int s) {}
EXPORT void CALL RenderCallback(void) {}
