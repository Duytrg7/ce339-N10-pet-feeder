"""
CE339 Nhom N07 - SV4 (AI + Do dac)
Mo phong va danh gia thuat toan Sliding Z-score phat hien thu cung bo an bat thuong.
Logic khop 100% voi firmware/src/AnomalyDetector.cpp tren ESP32.
"""

import csv
import math
import os
import random
from collections import deque
from dataclasses import dataclass
from typing import List, Tuple


@dataclass
class AnomalyResult:
    ready: bool
    is_anomaly: bool
    eaten_g: float
    mean_g: float
    std_g: float
    z_score: float
    samples: int


class SlidingZScoreDetector:
    """Ban Python tham chieu trung khop tuyet doi voi AnomalyDetector.cpp."""

    def __init__(
        self,
        window_size: int = 14,
        min_samples: int = 5,
        z_threshold: float = 2.0,
        min_std_dev: float = 2.0,
    ):
        self.window_size = window_size
        self.min_samples = min_samples
        self.z_threshold = z_threshold
        self.min_std_dev = min_std_dev
        self.window: deque[float] = deque(maxlen=window_size)

    def reset(self) -> None:
        self.window.clear()

    def _compute_stats(self) -> Tuple[float, float]:
        n = len(self.window)
        if n == 0:
            return 0.0, 0.0
        mean = sum(self.window) / n
        var = sum((x - mean) ** 2 for x in self.window) / n
        return mean, math.sqrt(var)

    def evaluate(self, eaten_g: float) -> AnomalyResult:
        eaten_g = max(0.0, float(eaten_g))
        ready = len(self.window) >= self.min_samples

        if not ready:
            self.window.append(eaten_g)
            mean, std = self._compute_stats()
            return AnomalyResult(
                ready=False,
                is_anomaly=False,
                eaten_g=eaten_g,
                mean_g=mean,
                std_g=std,
                z_score=0.0,
                samples=len(self.window),
            )

        mean, std = self._compute_stats()
        denom = max(std, self.min_std_dev)
        z = (eaten_g - mean) / denom
        is_anomaly = z <= -self.z_threshold

        # Chi cap nhat baseline neu bua an binh thuong
        if not is_anomaly:
            self.window.append(eaten_g)

        return AnomalyResult(
            ready=True,
            is_anomaly=is_anomaly,
            eaten_g=eaten_g,
            mean_g=mean,
            std_g=std,
            z_score=z,
            samples=len(self.window),
        )


def generate_test_scenarios(seed: int = 42) -> List[dict]:
    """
    Sinh bo kich ban kiem thu gom cac bua an binh thuong va bat thuong:
    - Warm-up: 6 bua an binh thuong quanh 40g (khong tinh vao chi so danh gia)
    - Normal: 40 bua an binh thuong (36g - 44g)
    - Skipped meal (bo an hoan toan): 0g - 3g
    - Partial skip (an it bat thuong): 12g - 22g
    - Consecutive skip (bo an 3 bua lien tiep - kiem chung khong lech baseline)
    """
    rng = random.Random(seed)
    rows = []
    meal_id = 1

    def add_meals(scenario_name: str, values: List[float], label: int, evaluate_flag: int = 1):
        nonlocal meal_id
        for v in values:
            rows.append(
                {
                    "meal_id": meal_id,
                    "scenario": scenario_name,
                    "eaten_g": round(max(0.0, v), 2),
                    "ground_truth": label,  # 0 = binh thuong, 1 = bo an bat thuong
                    "eval_counted": evaluate_flag,
                }
            )
            meal_id += 1

    # 1. Giai doan khoi tao baseline (warm-up)
    add_meals("warmup_normal", [40.0, 39.2, 41.1, 38.8, 40.5, 39.7], label=0, evaluate_flag=0)

    # 2. Chuoi an binh thuong on dinh
    add_meals("normal_stable", [rng.gauss(40.0, 1.5) for _ in range(15)], label=0)

    # 3. Bo an hoan toan 1 bua
    add_meals("skip_full_single", [0.0], label=1)

    # 4. Tro lai binh thuong
    add_meals("normal_recovery_1", [rng.gauss(40.0, 1.6) for _ in range(8)], label=0)

    # 5. An it bat thuong (con thua > 50% khau phan)
    add_meals("skip_partial", [18.5, 22.0], label=1)

    # 6. Dao dong nhe binh thuong (kiem tra khong bao gia)
    add_meals("normal_mild_dip", [37.0, 38.2, 41.5, 39.0, 37.5, 40.8], label=0)

    # 7. Bo an 3 bua lien tiep (kiem tra chong o nhiem baseline)
    add_meals("skip_consecutive_3", [2.0, 0.5, 10.0], label=1)

    # 8. Tro lai binh thuong
    add_meals("normal_recovery_2", [rng.gauss(40.0, 1.4) for _ in range(11)], label=0)

    # 9. An rat it do met (4 bua xen ke)
    add_meals("skip_intermittent_1", [15.0], label=1)
    add_meals("normal_between_1", [39.5, 40.4], label=0)
    add_meals("skip_intermittent_2", [5.0], label=1)
    add_meals("normal_between_2", [38.9, 41.0], label=0)
    add_meals("skip_intermittent_3", [24.0], label=1)
    add_meals("normal_end", [40.1, 39.6, 40.2], label=0)

    return rows


def run_simulation(output_csv: str = "meal_scenarios.csv") -> dict:
    detector = SlidingZScoreDetector(window_size=14, min_samples=5, z_threshold=2.0, min_std_dev=2.0)
    scenarios = generate_test_scenarios()

    tp = fp = tn = fn = 0
    results_out = []

    for row in scenarios:
        res = detector.evaluate(row["eaten_g"])
        pred = 1 if res.is_anomaly else 0
        gt = row["ground_truth"]

        if row["eval_counted"] == 1:
            if gt == 1 and pred == 1:
                tp += 1
            elif gt == 0 and pred == 1:
                fp += 1
            elif gt == 0 and pred == 0:
                tn += 1
            elif gt == 1 and pred == 0:
                fn += 1

        results_out.append(
            {
                **row,
                "mean_g": round(res.mean_g, 2),
                "std_g": round(res.std_g, 2),
                "z_score": round(res.z_score, 2),
                "predicted": pred,
            }
        )

    os.makedirs(os.path.dirname(output_csv) or ".", exist_ok=True)
    with open(output_csv, "w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(results_out[0].keys()))
        writer.writeheader()
        writer.writerows(results_out)

    tpr = (tp / (tp + fn)) * 100.0 if (tp + fn) > 0 else 0.0
    fpr = (fp / (fp + tn)) * 100.0 if (fp + tn) > 0 else 0.0
    precision = (tp / (tp + fp)) * 100.0 if (tp + fp) > 0 else 0.0
    f1 = (2 * precision * tpr / (precision + tpr)) if (precision + tpr) > 0 else 0.0

    summary = {
        "TP": tp,
        "FP": fp,
        "TN": tn,
        "FN": fn,
        "TPR_detection_rate_pct": round(tpr, 2),
        "FPR_false_alarm_rate_pct": round(fpr, 2),
        "Precision_pct": round(precision, 2),
        "F1_pct": round(f1, 2),
        "output_csv": output_csv,
    }
    return summary


if __name__ == "__main__":
    out_path = os.path.join(os.path.dirname(__file__), "meal_scenarios.csv")
    metrics = run_simulation(out_path)
    print("=== KET QUA MO PHONG SLIDING Z-SCORE ===")
    for k, v in metrics.items():
        print(f"  {k}: {v}")
