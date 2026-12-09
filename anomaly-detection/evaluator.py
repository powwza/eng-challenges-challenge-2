class Evaluator:
    def __init__(self) -> None:
        self.true_positives = 0
        self.false_positives = 0
        self.false_negatives = 0

    def evaluate(self, json_data, is_anomaly):
        actually_anomaly = bool(json_data.get("faults", {}).get("last_active"))

        if is_anomaly and actually_anomaly:
            self.true_positives += 1
        elif is_anomaly == True and actually_anomaly == False:
            self.false_positives += 1
        elif is_anomaly == False and actually_anomaly == True:
            self.false_negatives += 1

    def precision(self):
        return (
            self.true_positives / total
            if (total := self.true_positives + self.false_positives)
            else 0
        )

    def recall(self):
        return (
            self.true_positives / total
            if (total := self.true_positives + self.false_negatives)
            else 0
        )

    def f1(self, precision, recall):
        return 2 * (precision * recall) / total if (total := precision + recall) else 0
