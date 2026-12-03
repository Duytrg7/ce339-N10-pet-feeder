#ifndef FOOD_ALERT_SERVICE_H
#define FOOD_ALERT_SERVICE_H

#include <stddef.h>
#include <stdint.h>

/**
 * Low-food alert detector with Hysteresis + Consecutive-sample debounce.
 *
 * Prevents repeated MQTT "low_food" spam when hopper load cell reading
 * fluctuates around the warning threshold.
 *
 * State transitions:
 *   NORMAL   -> LOW_FOOD : hopper_g <= lowThresholdG  (for debounceSamples reads)
 *   LOW_FOOD -> NORMAL   : hopper_g >= lowThresholdG + hysteresisG (for debounceSamples reads)
 */
enum class FoodAlertTransition : uint8_t {
    NONE = 0,
    ENTER_LOW_FOOD = 1, // Emit MQTT event "low_food" ONCE
    RECOVERED = 2       // Hopper refilled above upper threshold
};

class FoodAlertService {
public:
    FoodAlertService(float lowThresholdG = 200.0f,
                     float hysteresisG = 30.0f,
                     uint8_t debounceSamples = 3);

    /**
     * Feed latest filtered hopper weight (grams).
     * Returns ENTER_LOW_FOOD exactly once when entering low-food state.
     */
    FoodAlertTransition update(float hopperGrams);

    /**
     * Update thresholds at runtime (e.g. from ce339/N07/feeder/01/config).
     */
    void setThresholds(float lowThresholdG, float hysteresisG = 30.0f, uint8_t debounceSamples = 3);

    /**
     * Reset state machine to NORMAL.
     */
    void reset();

    bool isLowFood() const { return _isLowFood; }
    float getLowThreshold() const { return _lowThresholdG; }
    float getHighThreshold() const { return _lowThresholdG + _hysteresisG; }

    /**
     * Format MQTT JSON payload for topic: ce339/N07/feeder/01/event
     */
    size_t formatLowFoodEventJson(float hopperGrams,
                                  uint64_t timestampSec,
                                  char* outBuf,
                                  size_t outBufSize) const;

private:
    float _lowThresholdG;
    float _hysteresisG;
    uint8_t _debounceSamples;

    bool _isLowFood;
    uint8_t _enterCount;
    uint8_t _exitCount;
};

#endif // FOOD_ALERT_SERVICE_H
