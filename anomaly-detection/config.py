import os
from dotenv import load_dotenv

load_dotenv()

# -------------------------------
# MQTT simulator connection config
BROKER = "engf0001.cs.ucl.ac.uk"
PORT = 1883
DATA_STREAM = "three_faults"
TOPIC = "bioreactor_sim/" + DATA_STREAM + "/telemetry/summary"

# -------------------------------
# Thingsboard config
THINGSBOARD_HOST = "mqtt.eu.thingsboard.cloud"
THINGSBOARD_PORT = 8883  # Use 1883 for plain MQTT without TLS
ACCESS_TOKEN = os.environ[
    "TB_ACCESS_TOKEN"
]  # From thingsboard -> Bioreactor (anomaly detector) -> Details -> Copy access token (put this in .env file)

# -------------------------------
# Local bioreactor config
EVALUATOR_ON = True
PH_BASE_SIGMA = 0.15
TEMPC_BASE_SIGMA = 0.45
HEATER_EFF_SETPOINT = 0.038
HEATER_EFF_BASE_SIGMA = 0.003
MAX_DOSING_PWM = 0.03  # (reasonable max for no anomaly)
