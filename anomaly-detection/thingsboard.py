from typing import Any

import paho.mqtt.client as mqtt
from paho.mqtt.enums import CallbackAPIVersion

import json

import config


def to_thingsboard_payload(
    report: dict,
    anomaly_detected: bool,
    precision: float | None = None,
    recall: float | None = None,
    f1: float | None = None,
    pr_auc: float | None = None,
    pr_curve: list[Any] | None = None,
) -> dict:
    faults = report.get("faults", {})
    last_active = faults.get("last_active", [])
    counts = faults.get("counts", {})

    values: dict[str, Any] = {
        "window_seconds": report["window"]["seconds"],
        "window_samples": report["window"]["samples"],
        "temperature_C_mean": report["temperature_C"]["mean"],
        "temperature_C_min": report["temperature_C"]["min"],
        "temperature_C_max": report["temperature_C"]["max"],
        "pH_mean": report["pH"]["mean"],
        "pH_min": report["pH"]["min"],
        "pH_max": report["pH"]["max"],
        "rpm_mean": report["rpm"]["mean"],
        "rpm_min": report["rpm"]["min"],
        "rpm_max": report["rpm"]["max"],
        "heater_pwm": report["actuators_avg"]["heater_pwm"],
        "motor_pwm": report["actuators_avg"]["motor_pwm"],
        "acid_pwm": report["actuators_avg"]["acid_pwm"],
        "base_pwm": report["actuators_avg"]["base_pwm"],
        "dosing_acid_l": report["dosing_l"]["acid"],
        "dosing_base_l": report["dosing_l"]["base"],
        "heater_energy_Wh": report["heater_energy_Wh"],
        "photoevents": report["photoevents"],
        "setpoint_temperature_C": report["setpoints"]["temperature_C"],
        "setpoint_pH": report["setpoints"]["pH"],
        "setpoint_rpm": report["setpoints"]["rpm"],
        "anomaly": anomaly_detected,
        "fault_count": len(last_active),
        "faults_last_active": (
            ", ".join(item["name"] for item in last_active) if last_active else "none"
        ),
        "fault_counts_json": json.dumps(counts),
    }

    # Optional model evaluation fields (only sent when available)
    opt_precision = precision if precision is not None else report.get("precision")
    opt_recall = recall if recall is not None else report.get("recall")
    opt_f1 = f1 if f1 is not None else report.get("f1")
    opt_pr_curve = pr_curve if pr_curve is not None else report.get("pr_curve")
    opt_pr_auc = pr_auc if pr_auc is not None else report.get("pr_auc")

    if opt_precision is not None:
        values["precision"] = float(opt_precision)
    if opt_recall is not None:
        values["recall"] = float(opt_recall)
    if opt_f1 is not None:
        values["f1"] = float(opt_f1)

    if opt_pr_curve:
        curve_pts = normalize_pr_curve(opt_pr_curve)
        if curve_pts:
            values["pr_curve"] = curve_pts
            if opt_pr_auc is None:
                opt_pr_auc = compute_pr_auc(
                    [(p["recall"], p["precision"]) for p in curve_pts]
                )

    if opt_pr_auc is not None:
        values["pr_auc"] = float(opt_pr_auc)

    return {
        "ts": int(report["window"]["end"] * 1000),
        "values": values,
    }


def connect_client() -> mqtt.Client:
    client = mqtt.Client(CallbackAPIVersion.VERSION2)
    client.username_pw_set(config.ACCESS_TOKEN)
    # For TLS (port 8883), point to the downloaded CA certificate:
    # https://eu.thingsboard.cloud/api/device-connectivity/mqtts/certificate/download
    if config.THINGSBOARD_PORT == 8883:
        client.tls_set(ca_certs="ca.pem")
    client.connect(config.THINGSBOARD_HOST, config.THINGSBOARD_PORT, keepalive=60)
    client.loop_start()
    return client


def publish_window(
    client: mqtt.Client,
    report: dict,
    anomaly_detected: bool,
    precision: float | None = None,
    recall: float | None = None,
    f1: float | None = None,
    pr_auc: float | None = None,
    pr_curve: list[Any] | None = None,
) -> None:
    payload = to_thingsboard_payload(
        report,
        anomaly_detected,
        precision=precision,
        recall=recall,
        f1=f1,
        pr_auc=pr_auc,
        pr_curve=pr_curve,
    )
    result = client.publish("v2/t", json.dumps(payload), qos=1)
    result.wait_for_publish()


def compute_pr_auc(points: list[tuple[float, float]]) -> float:
    if not points:
        return 0.0
    ordered = sorted(points, key=lambda p: p[0])

    # Anchor at recall = 0.0 so the area from 0 to min_recall isn't dropped
    if ordered[0][0] > 0.0:
        ordered.insert(0, (0.0, ordered[0][1]))

    auc = 0.0
    for (r0, p0), (r1, p1) in zip(ordered, ordered[1:]):
        auc += (r1 - r0) * (p0 + p1) * 0.5
    return max(0.0, min(1.0, auc))


def normalize_pr_curve(pr_curve: list[Any]) -> list[dict[str, float]]:
    normalized = []
    for pt in pr_curve:
        if isinstance(pt, dict) and "recall" in pt and "precision" in pt:
            normalized.append(
                {"recall": float(pt["recall"]), "precision": float(pt["precision"])}
            )
        elif isinstance(pt, (list, tuple)) and len(pt) >= 2:
            normalized.append({"recall": float(pt[0]), "precision": float(pt[1])})
    normalized.sort(key=lambda p: p["recall"])
    return normalized
