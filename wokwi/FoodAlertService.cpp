// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi, giả lập khối lượng)
#define WOKWI_SIM

#include "FoodAlertService.h"
#include <stdio.h>

FoodAlertService::FoodAlertService(float lowThresholdG,
                                   float hysteresisG,
                                   uint8_t debounceSamples)
    : _lowThresholdG(lowThresholdG),
      _hysteresisG(hysteresisG),
      _debounceSamples(debounceSamples),
      _isLowFood(false),
      _enterCount(0),
      _exitCount(0) {
    setThresholds(lowThresholdG, hysteresisG, debounceSamples);
}

void FoodAlertService::setThresholds(float lowThresholdG,
                                     float hysteresisG,
                                     uint8_t debounceSamples) {
    if (lowThresholdG < 0.0f) lowThresholdG = 0.0f;
    if (hysteresisG < 1.0f) hysteresisG = 1.0f;
    if (debounceSamples < 1) debounceSamples = 1;

    _lowThresholdG = lowThresholdG;
    _hysteresisG = hysteresisG;
    _debounceSamples = debounceSamples;
}

void FoodAlertService::reset() {
    _isLowFood = false;
    _enterCount = 0;
    _exitCount = 0;
}

FoodAlertTransition FoodAlertService::update(float hopperGrams) {
    const float highThresholdG = _lowThresholdG + _hysteresisG;

    if (!_isLowFood) {
        _exitCount = 0;
        if (hopperGrams <= _lowThresholdG) {
            _enterCount++;
            if (_enterCount >= _debounceSamples) {
                _isLowFood = true;
                _enterCount = 0;
                return FoodAlertTransition::ENTER_LOW_FOOD;
            }
        } else {
            _enterCount = 0;
        }
    } else {
        _enterCount = 0;
        if (hopperGrams >= highThresholdG) {
            _exitCount++;
            if (_exitCount >= _debounceSamples) {
                _isLowFood = false;
                _exitCount = 0;
                return FoodAlertTransition::RECOVERED;
            }
        } else {
            _exitCount = 0;
        }
    }

    return FoodAlertTransition::NONE;
}

size_t FoodAlertService::formatLowFoodEventJson(float hopperGrams,
                                                uint64_t timestampSec,
                                                char* outBuf,
                                                size_t outBufSize) const {
    if (!outBuf || outBufSize == 0) return 0;

    int written = snprintf(
        outBuf,
        outBufSize,
        "{\"ts\":%llu,\"type\":\"low_food\",\"hopper_g\":%.2f,\"low_thresh_g\":%.2f,\"high_thresh_g\":%.2f}",
        static_cast<unsigned long long>(timestampSec),
        hopperGrams,
        _lowThresholdG,
        getHighThreshold()
    );
    return (written > 0) ? static_cast<size_t>(written) : 0;
}
