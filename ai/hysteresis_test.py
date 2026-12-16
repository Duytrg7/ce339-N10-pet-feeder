"""
CE339 Nhom N07 - SV4 (AI + Do dac)
Kiem chung logic canh bao het thuc an co Hysteresis + Debounce
so sanh voi nguong don (Single Threshold) khi load cell nhieu quanh nguong 200g.
"""

import csv
import math
import os
import random


class FoodAlertHysteresis:
    """Ban Python trung khop 100% voi firmware/src/FoodAlertService.cpp."""

    def __init__(self, low_threshold_g: float = 200.0, hysteresis_g: float = 30.0, debounce_samples: int = 3):
        self.low_threshold_g = low_threshold_g
        self.hysteresis_g = hysteresis_g
        self.debounce_samples = debounce_samples
        self.is_low_food = False
        self._enter_cnt = 0
        self._exit_cnt = 0

    def update(self, hopper_g: float) -> str:
        high_thresh = self.low_threshold_g + self.hysteresis_g
        if not self.is_low_food:
            self._exit_cnt = 0
            if hopper_g <= self.low_threshold_g:
                self._enter_cnt += 1
                if self._enter_cnt >= self.debounce_samples:
                    self.is_low_food = True
                    self._enter_cnt = 0
                    return "ENTER_LOW_FOOD"
            else:
                self._enter_cnt = 0
        else:
            self._enter_cnt = 0
            if hopper_g >= high_thresh:
                self._exit_cnt += 1
                if self._exit_cnt >= self.debounce_samples:
                    self.is_low_food = False
                    self._exit_cnt = 0
                    return "RECOVERED"
            else:
                self._exit_cnt = 0
        return "NONE"


def run_hysteresis_benchmark(output_csv: str = "hysteresis_sim.csv", seed: int = 7) -> dict:
    rng = random.Random(seed)
    low_thresh = 200.0
    hyst = 30.0

    # Sinh chuoi gia tri hopper_g:
    # 1. Giam dan tu 260g xuong 200g
    # 2. Dao dong nhieu quanh nguong 200g (+/- 5g) trong 40 mau
    # 3. Giam tiep xuong 170g
    # 4. Nap them thuc an len 350g
    # 5. Giam lai xuong 190g (dao dong quanh 200g)
    series = []
    for i in range(15):
        series.append(260.0 - i * 4.0 + rng.uniform(-1.5, 1.5))
    for i in range(40):
        series.append(200.0 + 4.5 * math.sin(i * 0.8) + rng.uniform(-2.0, 2.0))
    for i in range(15):
        series.append(195.0 - i * 2.0 + rng.uniform(-1.5, 1.5))
    for i in range(15):
        series.append(165.0 + i * 13.0 + rng.uniform(-1.5, 1.5))
    for i in range(25):
        series.append(200.0 + 4.0 * math.cos(i * 0.9) + rng.uniform(-1.5, 1.5))

    detector = FoodAlertHysteresis(low_threshold_g=low_thresh, hysteresis_g=hyst, debounce_samples=3)

    single_prev_low = False
    single_triggers = 0
    hyst_triggers = 0
    rows = []

    for idx, val in enumerate(series, start=1):
        val = round(val, 2)
        # Nguong don (khong hysteresis)
        single_now_low = val <= low_thresh
        single_event = 1 if (single_now_low and not single_prev_low) else 0
        single_triggers += single_event
        single_prev_low = single_now_low

        # Co hysteresis + debounce
        transition = detector.update(val)
        hyst_event = 1 if transition == "ENTER_LOW_FOOD" else 0
        hyst_triggers += hyst_event

        rows.append(
            {
                "sample": idx,
                "hopper_g": val,
                "single_thresh_alert": single_event,
                "hysteresis_alert": hyst_event,
                "hysteresis_state": "LOW_FOOD" if detector.is_low_food else "NORMAL",
                "transition": transition,
            }
        )

    os.makedirs(os.path.dirname(output_csv) or ".", exist_ok=True)
    with open(output_csv, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        writer.writeheader()
        writer.writerows(rows)

    return {
        "total_samples": len(series),
        "single_threshold_alerts": single_triggers,
        "hysteresis_alerts": hyst_triggers,
        "expected_alerts_for_2_depletions": 2,
        "pass": hyst_triggers == 2,
        "output_csv": output_csv,
    }


if __name__ == "__main__":
    out_path = os.path.join(os.path.dirname(__file__), "hysteresis_sim.csv")
    res = run_hysteresis_benchmark(out_path)
    print("=== KET QUA SO SANH HYSTERESIS ===")
    for k, v in res.items():
        print(f"  {k}: {v}")
