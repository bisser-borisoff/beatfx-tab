/* SPDX-License-Identifier: GPL-3.0-only
 *
 * hotcue: see hotcue.h. */
#include "hotcue.h"

#include <stdatomic.h>
#include <stddef.h>

#define HC_DECKS 4

static hc_call_fn g_call;
static hc_word_fn g_word;
static atomic_uintptr_t g_facade[HC_DECKS];

static uintptr_t direct_word(uintptr_t addr) { return *(const volatile uintptr_t *)addr; }

void hc_init(hc_call_fn call, hc_word_fn read_word)
{
    g_call = call;
    g_word = read_word ? read_word : direct_word;
    for (int d = 0; d < HC_DECKS; d++) atomic_store(&g_facade[d], 0);
}

void hc_captured(int deck, void *facade)
{
    if (deck < 0 || deck >= HC_DECKS) return;
    atomic_store(&g_facade[deck], (uintptr_t)facade);
}

/* The object's first word is the facade's vtable, and that vtable's jump slot is the function the mod calls. */
static int facade_ok(uintptr_t f)
{
    if (!f || !g_word) return 0;
    if (g_word(f) != (uintptr_t)FW_CUECTL_VT) return 0;
    return g_word((uintptr_t)FW_CUECTL_VT + sizeof(uintptr_t) * FW_CUE_JUMP_SLOT) == (uintptr_t)FW_CUE_JUMP;
}

int hc_state(int deck)
{
    if (deck < 0 || deck >= HC_DECKS || !facade_ok(atomic_load(&g_facade[deck]))) return HC_OFF_NOT_CAPTURED;
    return HC_OFF_NONE;
}

void *hc_take(int deck)
{
    if (deck < 0 || deck >= HC_DECKS || !g_call) return NULL;
    uintptr_t f = atomic_load(&g_facade[deck]);
    return facade_ok(f) ? (void *)f : NULL;
}

int hc_call(void *facade, int kind)
{
    if (!facade || kind < HC_KIND_MIN || kind > HC_KIND_MAX || !g_call) return 0;
    g_call(facade, (uint32_t)kind, HC_BEHAVIOUR, HC_SLIP);
    return 1;
}

int hc_fire(int deck, int kind)
{
    if (kind < HC_KIND_MIN || kind > HC_KIND_MAX) return 0;
    return hc_call(hc_take(deck), kind);
}
