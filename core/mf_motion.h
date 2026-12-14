/*
 * Motion: "the wearable was picked up or moved". Two ways in, one verdict.
 *
 *  A sample stream: acceleration in milli g from the board's accelerometer. Gravity is estimated with a slow low pass and taken away, so a
 *  board that is merely tilted over a long time (a sleeper turning over) is not moving, and what is left is the shaking of the wearer.
 *  Movement starts when the leaky count of samples above `on_mg` reaches `onset_net` (one knock is one sample, walking is dozens) and
 *  ends `hold_ms` after the last sample above `off_mg`. Used where a board streams samples, and by the host tests on recorded traces.
 *
 *  A hardware wake event: the LSM6DS3TR-C raises INT1 when the acceleration changes by more than its wake threshold, without the
 *  processor reading anything (ports/zephyr/mf_motion_lsm6.c). The event is the start; the detector holds it for `hold_ms`.
 *
 * What the application does with a start: the advertising schedule goes back to fast (mf_dev_reset_event, as for speech and a button
 * press), and the speech detector is told to learn the background quickly (mf_vad_relearn),
 * because a moved wearer is probably somewhere else. The speech detector never depends on it. Plain C, time as an argument.
 */
#ifndef MF_MOTION_H
#define MF_MOTION_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t on_mg;            /* a sample whose acceleration (gravity removed) is above this counts towards a start, default 120 */
    uint16_t off_mg;           /* below this a sample no longer holds movement, default 60 */
    uint32_t hold_ms;          /* movement lasts this long after the last sample above off_mg, default 3000 */
    uint32_t gravity_tau_ms;   /* the gravity estimate follows the sensor with this time constant, default 800 */
    uint8_t onset_net;         /* net samples above on_mg (a leaky count) for a start, default 3 */
} mf_motion_cfg_t;

typedef struct {
    mf_motion_cfg_t cfg;
    bool have_gravity;
    int32_t g[3];              /* the gravity estimate, in milli g, scaled by 16 */
    uint64_t last_sample_ms;
    uint64_t last_move_ms;     /* the last sample or event that held movement */
    uint8_t count;
    bool moving;
    uint32_t starts;
} mf_motion_t;

void mf_motion_init(mf_motion_t *m, const mf_motion_cfg_t *cfg);   /* NULL: the defaults above */

/* One accelerometer sample. Returns true on the sample that starts a movement. */
bool mf_motion_sample(mf_motion_t *m, int x_mg, int y_mg, int z_mg, uint64_t now_ms);

/* The hardware says the wearable moved. Returns true when that starts a movement (false while one is already held). */
bool mf_motion_wake(mf_motion_t *m, uint64_t now_ms);

/* Is the wearable moving now: a start was seen and `hold_ms` has not run out since the last sign of movement. */
bool mf_motion_moving(const mf_motion_t *m, uint64_t now_ms);

uint32_t mf_motion_starts(const mf_motion_t *m);

#endif
