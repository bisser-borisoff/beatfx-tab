/* SPDX-License-Identifier: GPL-3.0-only
 * Unit tests for hotcue.c: the captured CueLoopControlFacade, its checks (the object's vtable and the vtable's slot 6) and
 * the pad call with its kind range, against a fake call function and a fake word reader. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hotcue.h"

static int fails, checks;
#define CHECK(c)                                                                  \
    do {                                                                          \
        checks++;                                                                 \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

typedef struct {
    uintptr_t vt; /* first word: FW_CUECTL_VT for a valid facade */
    int pad;
} facade_t;
static facade_t fac[4];

typedef struct { void *self; uint32_t kind, beh, slip; } rec_t;
static rec_t rec[16];
static int nrec;
static void fake_call(void *self, uint32_t kind, uint32_t beh, uint32_t slip)
{
    if (nrec < 16) rec[nrec] = (rec_t){ self, kind, beh, slip };
    nrec++;
}

static uintptr_t slot_word = FW_CUE_JUMP; /* what the fake reader says is in the vtable's slot 6 */
static int slot_reads;
static uintptr_t fake_word(uintptr_t addr)
{
    if (addr == (uintptr_t)FW_CUECTL_VT + 8u * FW_CUE_JUMP_SLOT) {
        slot_reads++;
        return slot_word;
    }
    return *(const uintptr_t *)addr; /* the facade's first word (a test object) */
}

static void setup(void)
{
    nrec = 0;
    slot_reads = 0;
    slot_word = FW_CUE_JUMP;
    memset(rec, 0, sizeof rec);
    hc_init(fake_call, fake_word);
    for (int i = 0; i < 4; i++) {
        fac[i].vt = FW_CUECTL_VT;
        hc_captured(i, &fac[i]);
    }
}

static void test_hc_fires_kind(void)
{
    setup();
    CHECK(hc_state(2) == HC_OFF_NONE);
    CHECK(hc_fire(2, 3) == 1);
    CHECK(nrec == 1);
    CHECK(rec[0].self == &fac[2]);
    CHECK(rec[0].kind == 3 && rec[0].beh == 0 && rec[0].slip == 0);
    CHECK(hc_fire(0, 1) == 1 && hc_fire(3, 8) == 1);
    CHECK(nrec == 3 && rec[1].kind == 1 && rec[1].self == &fac[0] && rec[2].kind == 8 && rec[2].self == &fac[3]);
}

/* report H5: the firmware does not bound the kind (index 10 holds a vtable pointer, 11 holds 1): only 1..8 go out */
static void test_hc_kind_range(void)
{
    setup();
    const int bad[] = { 0, 9, 10, 11, -1, 255, 1 << 20 };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(hc_fire(1, bad[i]) == 0);
    CHECK(nrec == 0);
}

static void test_hc_vtable(void)
{
    setup();
    fac[1].vt = 0x2bce368u; /* the play/pause facade's vtable: another object */
    CHECK(hc_state(1) == HC_OFF_NOT_CAPTURED);
    CHECK(hc_fire(1, 2) == 0);
    hc_captured(2, NULL);
    CHECK(hc_state(2) == HC_OFF_NOT_CAPTURED);
    CHECK(hc_fire(2, 2) == 0);
    CHECK(hc_state(-1) == HC_OFF_NOT_CAPTURED && hc_state(4) == HC_OFF_NOT_CAPTURED);
    CHECK(hc_fire(-1, 2) == 0 && hc_fire(4, 2) == 0);
    CHECK(nrec == 0);
}

/* the vtable's slot 6 must be the function the mod calls: else the address is not that object's jump */
static void test_hc_slot(void)
{
    setup();
    slot_word = 0x1429420u; /* slot 7, exitHotCuePlay */
    CHECK(hc_state(0) == HC_OFF_NOT_CAPTURED);
    CHECK(hc_fire(0, 1) == 0);
    CHECK(slot_reads > 0);
    CHECK(nrec == 0);
}

static void test_hc_no_call(void)
{
    nrec = 0;
    hc_init(NULL, fake_word);
    fac[0].vt = FW_CUECTL_VT;
    hc_captured(0, &fac[0]);
    CHECK(hc_fire(0, 1) == 0);
    CHECK(nrec == 0);
}

static void test_hc_recapture(void)
{
    setup();
    static facade_t other = { FW_CUECTL_VT, 0 };
    hc_captured(1, &other);
    CHECK(hc_fire(1, 4) == 1);
    CHECK(nrec == 1 && rec[0].self == &other);
    hc_init(fake_call, fake_word); /* init forgets every facade */
    CHECK(hc_state(1) == HC_OFF_NOT_CAPTURED);
}

int main(void)
{
    test_hc_fires_kind();
    test_hc_kind_range();
    test_hc_vtable();
    test_hc_slot();
    test_hc_no_call();
    test_hc_recapture();
    printf("test_hotcue: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
