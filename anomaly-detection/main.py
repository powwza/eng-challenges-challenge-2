import paho.mqtt.client as mqtt
from paho.mqtt.enums import CallbackAPIVersion

import json
import math

import config
import z_scorer
import evaluator
import thingsboard as tb

mqttc = mqtt.Client(CallbackAPIVersion.VERSION2)


class Bioreactor:
    def __init__(self, thingsboard: mqtt.Client) -> None:
        self.ph = None
        self.tempC = None
        self.heaterEff = None

        self.thingsboard = thingsboard
        self.pr_points = []

        if config.EVALUATOR_ON:
            self.evaluator = evaluator.Evaluator()

    def analyse_sensor(self, sensor: z_scorer.SensorWindow) -> bool:
        d = len(sensor.mean_data)
        pool_z = sensor.pooled_z()
        if d < 15:
            if pool_z > 28 * math.sqrt(d / 30):
                return True
            return False

        mod_z = sensor.modified_z()

        print(mod_z, pool_z)

        if mod_z < -7.5 or mod_z > 7.5:
            return True
        elif pool_z > 28:
            return True
        else:
            return False

    def setup_callbacks(self) -> None:
        # The callback for when the client receives a CONNACK response from the server.
        @mqttc.connect_callback()
        def on_connect(client, userdata, flags, reason_code, properties):
            # Subscribing in on_connect() means that if we lose the connection and
            # reconnect then subscriptions will be renewed.
            client.subscribe(config.TOPIC)

            print(f"Connected with result code {reason_code} to topic {config.TOPIC}")

        # The callback for when a PUBLISH message is received from the server.
        @mqttc.message_callback()
        def on_message(client, userdata, msg):
            json_data = msg.payload.decode()
            data = json.loads(json_data)
            print(data)

            if not self.ph or not self.tempC or not self.heaterEff:
                self.ph = z_scorer.SensorWindow(
                    data["pH"]["mean"], data["setpoints"]["pH"], config.PH_BASE_SIGMA
                )
                self.tempC = z_scorer.SensorWindow(
                    data["temperature_C"]["mean"],
                    data["setpoints"]["temperature_C"],
                    config.TEMPC_BASE_SIGMA,
                )
                self.heaterEff = z_scorer.SensorWindow(
                    data["heater_energy_Wh"]
                    / max(data["actuators_avg"]["heater_pwm"], 0.05),
                    config.HEATER_EFF_SETPOINT,
                    config.HEATER_EFF_BASE_SIGMA,
                )
            else:
                self.ph.new_data(data["pH"]["mean"])
                self.tempC.new_data(data["temperature_C"]["mean"])
                self.heaterEff.new_data(
                    data["heater_energy_Wh"]
                    / max(data["actuators_avg"]["heater_pwm"], 0.05)
                )

            dosing_fault = (
                data["actuators_avg"]["base_pwm"] > config.MAX_DOSING_PWM
                or data["actuators_avg"]["acid_pwm"] > config.MAX_DOSING_PWM
            )

            is_anomaly = (
                self.analyse_sensor(self.ph)
                or self.analyse_sensor(self.tempC)
                or self.analyse_sensor(self.heaterEff)
                or dosing_fault
            )

            if config.EVALUATOR_ON:
                self.evaluator.evaluate(data, is_anomaly)
                precision = self.evaluator.precision()
                recall = self.evaluator.recall()
                f1 = self.evaluator.f1(precision, recall)

                print("P: ", precision)
                print("R: ", recall)
                print("F1: ", f1)

                if precision != 0 or recall != 0:
                    self.pr_points.append((recall, precision))
                    tb.publish_window(
                        self.thingsboard,
                        data,
                        is_anomaly,
                        precision,
                        recall,
                        f1,
                        pr_curve=self.pr_points,
                    )

                    return

            tb.publish_window(self.thingsboard, data, is_anomaly)

            # with open("data-example.txt", "w") as f:
            #     print(data["faults"]["last_active"])
            #     f.write(json_data)


def main():
    mqttc.connect(config.BROKER, config.PORT, 60)

    thingsboard = tb.connect_client()

    bioreactor = Bioreactor(thingsboard)
    bioreactor.setup_callbacks()

    # Blocking call that processes network traffic, dispatches callbacks and
    # handles reconnecting.
    mqttc.loop_forever()


if __name__ == "__main__":
    main()
