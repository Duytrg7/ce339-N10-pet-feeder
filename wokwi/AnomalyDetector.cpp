// Bản cho wokwi.com: bật chế độ mô phỏng (Wi-Fi Wokwi-GUEST, không RTC, hệ số cân Wokwi, giả lập khối lượng)
#define WOKWI_SIM

#include "AnomalyDetector.h"
#include <math.h>
#include <stdio.h>

AnomalyDetector::AnomalyDetector(uint8_t windowSize,
                                 uint8_t minSamples,
                                 float zThreshold,
                                 float minStdDev)
    : _windowSize(windowSize),
      _minSamples(minSamples),
      _zThreshold(zThreshold),
      _minStdDev(minStdDev),
      _head(0),
      _count(0),
      _lastMean(0.0f),
      _lastStdDev(0.0f) {
    setParams(windowSize, minSamples, zThreshold, minStdDev);
    reset();
}

void AnomalyDetector::reset() {
    for (uint8_t i = 0; i < MAX_WINDOW_SIZE; ++i) {
        _window[i] = 0.0f;
    }
    _head = 0;
    _count = 0;
    _lastMean = 0.0f;
    _lastStdDev = 0.0f;
}

void AnomalyDetector::setParams(uint8_t windowSize,
                                uint8_t minSamples,
                                float zThreshold,
                                float minStdDev) {
    if (windowSize < 3) windowSize = 3;
    if (windowSize > MAX_WINDOW_SIZE) windowSize = MAX_WINDOW_SIZE;
    if (minSamples < 2) minSamples = 2;
    if (minSamples > windowSize) minSamples = windowSize;
    if (zThreshold <= 0.0f) zThreshold = 2.0f;
    if (minStdDev < 0.1f) minStdDev = 0.1f;

    _windowSize = windowSize;
    _minSamples = minSamples;
    _zThreshold = zThreshold;
    _minStdDev = minStdDev;

    if (_count > _windowSize) {
        reset();
    }
}

void AnomalyDetector::pushSample(float value) {
    _window[_head] = value;
    _head = (_head + 1) % _windowSize;
    if (_count < _windowSize) {
        _count++;
    }
}

void AnomalyDetector::computeStats(float& mean, float& stdDev) const {
    if (_count == 0) {
        mean = 0.0f;
        stdDev = 0.0f;
        return;
    }

    double sum = 0.0;
    for (uint8_t i = 0; i < _count; ++i) {
        sum += static_cast<double>(_window[i]);
    }
    double m = sum / static_cast<double>(_count);

    double varSum = 0.0;
    for (uint8_t i = 0; i < _count; ++i) {
        double diff = static_cast<double>(_window[i]) - m;
        varSum += diff * diff;
    }
    double sd = sqrt(varSum / static_cast<double>(_count));

    mean = static_cast<float>(m);
    stdDev = static_cast<float>(sd);
}

AnomalyResult AnomalyDetector::evaluate(float eatenGrams) {
    if (eatenGrams < 0.0f) {
        eatenGrams = 0.0f;
    }

    AnomalyResult res;
    res.eatenGrams = eatenGrams;
    res.ready = (_count >= _minSamples);
    res.isAnomaly = false;
    res.mean = 0.0f;
    res.stdDev = 0.0f;
    res.zScore = 0.0f;
    res.sampleCount = _count;

    if (!res.ready) {
        // Warm-up phase: collect baseline meals
        pushSample(eatenGrams);
        computeStats(_lastMean, _lastStdDev);
        res.mean = _lastMean;
        res.stdDev = _lastStdDev;
        res.sampleCount = _count;
        return res;
    }

    // Compute baseline statistics BEFORE adding current meal
    float mean = 0.0f;
    float stdDev = 0.0f;
    computeStats(mean, stdDev);

    float denom = (stdDev > _minStdDev) ? stdDev : _minStdDev;
    float z = (eatenGrams - mean) / denom;

    res.mean = mean;
    res.stdDev = stdDev;
    res.zScore = z;
    res.isAnomaly = (z <= -_zThreshold);

    // Only update baseline with normal meals so consecutive skipped meals
    // do not drag the mean down and mask subsequent anomalies.
    if (!res.isAnomaly) {
        pushSample(eatenGrams);
        computeStats(_lastMean, _lastStdDev);
    } else {
        _lastMean = mean;
        _lastStdDev = stdDev;
    }

    res.sampleCount = _count;
    return res;
}

uint8_t AnomalyDetector::copyHistory(float* out, uint8_t maxCount) const {
    if (!out) return 0;
    uint8_t n = (_count < maxCount) ? _count : maxCount;
    // Oldest sample sits at _head when the window is full, otherwise at index 0
    uint8_t start = (_count == _windowSize) ? _head : 0;
    uint8_t skip = _count - n;
    for (uint8_t i = 0; i < n; ++i) {
        out[i] = _window[(start + skip + i) % _windowSize];
    }
    return n;
}

void AnomalyDetector::loadHistory(const float* in, uint8_t count) {
    reset();
    if (!in) return;
    for (uint8_t i = 0; i < count; ++i) {
        pushSample(in[i]);
    }
    computeStats(_lastMean, _lastStdDev);
}

size_t AnomalyDetector::formatEventJson(const AnomalyResult& res,
                                        uint64_t timestampSec,
                                        char* outBuf,
                                        size_t outBufSize) {
    if (!outBuf || outBufSize == 0) return 0;

    const char* eventType = res.isAnomaly ? "anomaly" : "meal_consumed";
    int written = snprintf(
        outBuf,
        outBufSize,
        "{\"ts\":%llu,\"type\":\"%s\",\"eaten_g\":%.2f,\"mean_g\":%.2f,\"std_g\":%.2f,\"z\":%.2f,\"samples\":%u}",
        static_cast<unsigned long long>(timestampSec),
        eventType,
        res.eatenGrams,
        res.mean,
        res.stdDev,
        res.zScore,
        static_cast<unsigned int>(res.sampleCount)
    );
    return (written > 0) ? static_cast<size_t>(written) : 0;
}
