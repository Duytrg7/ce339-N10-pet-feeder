#ifndef ANOMALY_DETECTOR_H
#define ANOMALY_DETECTOR_H

#include <stddef.h>
#include <stdint.h>

/**
 * Sliding Z-score anomaly detector for pet meal consumption (runs on ESP32).
 *
 * Detects abnormally low intake (pet skipping meal or eating significantly less
 * than its recent baseline) while preventing anomalous meals from polluting
 * the rolling baseline statistics.
 */
struct AnomalyResult {
    bool ready;          // true once baseline has at least minSamples meals
    bool isAnomaly;      // true if eatenGrams is abnormally low
    float eatenGrams;    // input meal consumption (g)
    float mean;          // rolling baseline mean before this meal (g)
    float stdDev;        // rolling baseline stdDev before this meal (g)
    float zScore;        // (eatenGrams - mean) / max(stdDev, minStdDev)
    uint8_t sampleCount; // current number of baseline samples stored
};

class AnomalyDetector {
public:
    static constexpr uint8_t MAX_WINDOW_SIZE = 30;

    /**
     * @param windowSize   Rolling window length (default 14 meals = 7 days x 2 meals)
     * @param minSamples   Minimum meals required before anomaly detection activates
     * @param zThreshold   Positive threshold; triggers when zScore <= -zThreshold
     * @param minStdDev    Lower bound for stdDev to avoid division-by-zero / oversensitivity
     */
    AnomalyDetector(uint8_t windowSize = 14,
                    uint8_t minSamples = 5,
                    float zThreshold = 2.0f,
                    float minStdDev = 2.0f);

    /**
     * Evaluate a completed meal and update the rolling baseline if normal.
     * @param eatenGrams Amount of food actually consumed by the pet (g).
     * @return AnomalyResult containing z-score, baseline stats, and anomaly flag.
     */
    AnomalyResult evaluate(float eatenGrams);

    /**
     * Reset rolling history (call when user significantly changes meal portion via config).
     */
    void reset();

    /**
     * Update detection parameters at runtime (e.g. from MQTT config topic).
     */
    void setParams(uint8_t windowSize, uint8_t minSamples, float zThreshold, float minStdDev = 2.0f);

    /**
     * Format an anomaly or meal_consumed JSON payload for MQTT topic:
     * ce339/N10/feeder/01/event
     */
    static size_t formatEventJson(const AnomalyResult& res,
                                  uint64_t timestampSec,
                                  char* outBuf,
                                  size_t outBufSize);

    /**
     * Copy baseline history (oldest -> newest) into out[]; returns number of values.
     * Used to persist the baseline in NVS so it survives a reboot.
     */
    uint8_t copyHistory(float* out, uint8_t maxCount) const;

    /**
     * Rebuild baseline from a saved history (oldest -> newest).
     */
    void loadHistory(const float* in, uint8_t count);

    float getZThreshold() const { return _zThreshold; }
    uint8_t getSampleCount() const { return _count; }
    float getLastMean() const { return _lastMean; }
    float getLastStdDev() const { return _lastStdDev; }

private:
    float _window[MAX_WINDOW_SIZE];
    uint8_t _windowSize;
    uint8_t _minSamples;
    float _zThreshold;
    float _minStdDev;

    uint8_t _head;
    uint8_t _count;
    float _lastMean;
    float _lastStdDev;

    void pushSample(float value);
    void computeStats(float& mean, float& stdDev) const;
};

#endif // ANOMALY_DETECTOR_H
