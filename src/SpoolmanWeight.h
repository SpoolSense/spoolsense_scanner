#ifndef SPOOLMAN_WEIGHT_H
#define SPOOLMAN_WEIGHT_H

// Grams left on a Spoolman spool. A remaining_weight Spoolman reports is kept
// as it is, 0 g included; only a spool without one gets initial - used.
inline float spoolmanRemainingGrams(bool reported, float remaining, float initial, float used) {
    if (reported) return remaining;
    const float calculated = initial - used;
    return calculated > 0.0f ? calculated : 0.0f;
}

#endif  // SPOOLMAN_WEIGHT_H
