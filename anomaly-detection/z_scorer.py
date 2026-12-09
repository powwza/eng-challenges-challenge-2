import math

from collections import deque
from statistics import median


class SensorWindow:
    def __init__(self, mean: float, setpoint: float, base_sigma: float):
        # Rolling windows of the past 30 seconds of readings
        # Remove min and max later if unused
        self.mean_data = deque(maxlen=30)
        self.setpoint = setpoint
        self.median = None
        self.base_sigma = base_sigma

        self.new_data(mean)

    def new_data(self, mean: float):
        error = mean - self.setpoint
        self.mean_data.append(error)
        self.median = self.median_t()

    def median_t(self) -> float:
        return median(self.mean_data)

    def mad_t(self) -> float:
        deviations = [abs(x - self.median) for x in self.mean_data]

        return median(deviations)

    def mean_ad_t(self) -> float:
        t = len(self.mean_data)
        total_deviation = sum(abs(x - self.median) for x in self.mean_data)

        return (1 / t) * total_deviation

    def modified_z(self) -> float:
        mad = self.mad_t()
        if mad == 0:
            mean_ad = self.mean_ad_t()
            if mean_ad == 0:
                return 0.0
            return (0.7979 * (self.mean_data[-1] - self.median)) / mean_ad
        return (0.6745 * (self.mean_data[-1] - self.median)) / mad

    def single_feature_z(self, x: float, mu: float, theta: float) -> float:
        return (x - mu) / theta

    def pooled_z(self) -> float:
        total = 0
        mad_t = self.mad_t()
        theta = self.theta_t(mad_t)
        d = len(self.mean_data)
        for i in range(d):
            total += (
                self.single_feature_z(self.mean_data[-1], 0, self.base_sigma) ** 2
            )

        return math.sqrt(total)

    def theta_t(self, mad_t: float) -> float:
        return 1.4826 * mad_t
