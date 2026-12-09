#include <assert.h>
#include <stdio.h>

#include "motion_window.h"

static struct motion_window w;

static void feed(const char *seconds)
{
    for (const char *s = seconds; *s != '\0'; s++) {
        (void) motion_window_feed(&w, *s == '1');
    }
}

int main(void)
{
    /* Sitting on a dock: never moving. */
    motion_window_reset(&w);
    feed("00000000000000000000");
    assert(!w.moving);

    /* One knock on the bedside table, even a long one, is not being worn. */
    motion_window_reset(&w);
    feed("0001100000000000");
    assert(!w.moving);

    /* Knocks spread through the night never add up. */
    motion_window_reset(&w);
    for (int i = 0; i < 500; i++) {
        feed("1000000000");
        assert(!w.moving);
    }

    /* Picked up and put on: three moving seconds in eight. */
    motion_window_reset(&w);
    feed("0010");
    assert(!w.moving);
    assert(!motion_window_feed(&w, true));
    assert(motion_window_feed(&w, true)); /* the change is reported once */
    assert(w.moving);
    assert(!motion_window_feed(&w, true));

    /* A pause in a walk does not flap; a whole still window ends it. */
    feed("0000000");
    assert(w.moving);
    assert(motion_window_feed(&w, false));
    assert(!w.moving);

    /* Movement right after reset counts from scratch. */
    motion_window_reset(&w);
    feed("11");
    assert(!w.moving);
    feed("1");
    assert(w.moving);

    printf("motion_window: ok\n");
    return 0;
}
