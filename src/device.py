from pathlib import Path
from typing import Any, cast

import numpy as np
import yaml
from qarray import ChargeSensedDotArray, DotArray
from qarray.noise_models import WhiteNoise
from qarray.qarray_types import (
    CddNonMaxwell,
    CdsNonMaxwell,
    CgdNonMaxwell,
    CgsNonMaxwell,
)

DEFAULT_VOLTAGE = 0.0


class Device:
    """
    A class to represent a quantum dot device, configured via a YAML file.

    This class acts as a wrapper around qarray's DotArray or ChargeSensedDotArray,
    allowing for easy configuration and control.
    """

    n_dots: int
    gate_names: list[str]
    voltages: dict[str, float]
    model: ChargeSensedDotArray | DotArray

    def __init__(self, config: str | Path | dict[str, Any]):
        config_dir = None
        if isinstance(config, Path):
            config_dir = config.parent

            with config.open("r", encoding="utf-8") as f:
                config = yaml.safe_load(f)

        elif isinstance(config, str):
            possible_path = Path(config)

            if "\n" not in config and possible_path.is_file():
                config_dir = possible_path.parent

                with possible_path.open("r", encoding="utf-8") as f:
                    config = yaml.safe_load(f)

            else:
                config = yaml.safe_load(config)

        if not isinstance(config, dict):
            raise TypeError("Device configuration must be a dictionary")

        self.n_dots = int(config["n_dots"])
        self.gate_names = list(config["gate_names"])
        self.voltages = {name: DEFAULT_VOLTAGE for name in self.gate_names}
        self.sensor_config = config.get("sensor_config")
        self.capacitances_config = config.get("capacitances", {})

        physical = config.get("physical_parameters", {})
        self.charge_carrier = str(physical.get("charge_carrier", "electrons"))
        self.temperature = float(physical.get("temperature", 0.1))
        self.coulomb_peak_width = float(physical.get("coulomb_peak_width", 0.0005))
        self.noise_amplitude = float(physical.get("noise_amplitude", 0.05))
        self.charging_energy = float(physical.get("charging_energy", 0.013))
        if self.charge_carrier not in ("electrons", "holes"):
            raise ValueError(f"Unsupported charge carrier: {self.charge_carrier}")

        self.carrier_sign = -1 if self.charge_carrier == "electrons" else 1

        Cdd, Cgd, Cds, Cgs = self._load_or_generate_capacitances(config_dir)

        # --------------------------------------------------
        # Construct QArray model
        # --------------------------------------------------

        if self.sensor_config:
            self.model = ChargeSensedDotArray(
                Cdd=Cdd,
                Cgd=Cgd,
                Cds=Cds,
                Cgs=Cgs,
                charge_carrier=self.charge_carrier,
                coulomb_peak_width=self.coulomb_peak_width,
                T=self.temperature,
                noise_model=WhiteNoise(amplitude=self.noise_amplitude),
            )

        else:
            self.model = DotArray(
                Cdd=Cdd,
                Cgd=Cgd,
                charge_carrier=self.charge_carrier,
                T=self.temperature,
            )

    def _charge_sensed_model(self) -> ChargeSensedDotArray | None:
        if isinstance(self.model, ChargeSensedDotArray):
            return self.model

        return None

    def _load_or_generate_capacitances(
        self,
        config_dir: Path | None,
    ) -> tuple[CddNonMaxwell, CgdNonMaxwell, CdsNonMaxwell, CgsNonMaxwell]:
        """Loads capacitance matrices from .npy files, YAML, or generates default ones."""

        def load_or_get_matrix(key):

            value = self.capacitances_config.get(key)

            if value is None:
                return None

            if isinstance(value, str):
                path = Path(value)

                if not path.is_absolute():
                    if config_dir is None:
                        raise ValueError(
                            f"Cannot resolve relative path for {key}: {value}"
                        )

                    path = config_dir / path

                return np.asarray(
                    np.load(path, allow_pickle=False),
                    dtype=float,
                )

            return np.asarray(value, dtype=float)

        Cdd = load_or_get_matrix("Cdd")
        Cgd = load_or_get_matrix("Cgd")
        Cds = load_or_get_matrix("Cds")
        Cgs = load_or_get_matrix("Cgs")

        if Cdd is None:
            Cdd = np.full((self.n_dots, self.n_dots), 0.1)
            np.fill_diagonal(Cdd, 0.0)

        if Cgd is None:
            n_gates = len(self.gate_names)
            Cgd = np.full((self.n_dots, n_gates), 0.2)
            # Assume plunger gates are the first n_dots gates
            plunger_indices = range(min(self.n_dots, n_gates))
            Cgd[plunger_indices, plunger_indices] = 1.0

        if self.sensor_config:
            n_sensors = len(self.sensor_config)
            if Cds is None:
                Cds = np.full((n_sensors, self.n_dots), 0.01)
            if Cgs is None:
                n_gates = len(self.gate_names)
                Cgs = np.full((n_sensors, n_gates), 0.05)
                # Set high coupling for sensor gates to their respective sensors
                for i, sensor_gate in enumerate(self.sensor_config.keys()):
                    if sensor_gate in self.gate_names:
                        gate_idx = self.gate_names.index(sensor_gate)
                        Cgs[i, gate_idx] = 1.0
        n_sensors = len(self.sensor_config or {})
        n_gates = len(self.gate_names)

        expected_shapes = {
            "Cdd": (self.n_dots, self.n_dots),
            "Cgd": (self.n_dots, n_gates),
        }

        if self.sensor_config:
            expected_shapes.update(
                {
                    "Cds": (n_sensors, self.n_dots),
                    "Cgs": (n_sensors, n_gates),
                }
            )

        matrices = {
            "Cdd": Cdd,
            "Cgd": Cgd,
            "Cds": Cds,
            "Cgs": Cgs,
        }

        for name, shape in expected_shapes.items():
            matrix = matrices[name]

            if matrix.shape != shape:
                raise ValueError(f"{name} has shape {matrix.shape}; expected {shape}")

            if not np.all(np.isfinite(matrix)):
                raise ValueError(f"{name} contains non-finite values")

        Cdd = cast(CddNonMaxwell, Cdd)
        Cgd = cast(CgdNonMaxwell, Cgd)
        Cds = cast(CdsNonMaxwell, Cds)
        Cgs = cast(CgsNonMaxwell, Cgs)
        return Cdd, Cgd, Cds, Cgs

    def set_voltage(self, gate_name: str, value: float):
        """Sets the voltage for a single specified gate."""
        if gate_name not in self.gate_names:
            raise ValueError(f"Gate '{gate_name}' not found in device configuration.")
        self.voltages[gate_name] = value

    def set_voltages(self, voltage_dict: dict[str, float]):
        """Sets voltages for multiple gates from a dictionary."""
        for gate_name, value in voltage_dict.items():
            self.set_voltage(gate_name, value)

    def scan_2d(
        self,
        x_gate: str,
        y_gate: str,
        x_range: tuple[float, float],
        y_range: tuple[float, float],
        resolution: int,
    ):
        """
        Performs a 2D voltage scan and simulates the device response.



        Args:
            x_gate: Name of the gate for the x-axis sweep.
            y_gate: Name of the gate for the y-axis sweep.
            x_range: A tuple (min, max) for the x-axis voltage sweep.
            y_range: A tuple (min, max) for the y-axis voltage sweep.
            resolution: The number of points for both x and y dimensions.

        Returns:
            A dictionary containing the simulation results and metadata for plotting.
        """
        # FIXME: This does not follow time inversion symetry. The sign of the gradient will change depending on sweep direction. It should not in a real device.
        x_min, x_max = x_range
        y_min, y_max = y_range

        if x_gate not in self.gate_names:
            raise ValueError(f"Unknown x gate: {x_gate}")

        if y_gate not in self.gate_names:
            raise ValueError(f"Unknown y gate: {y_gate}")

        if x_gate == y_gate:
            raise ValueError("X and Y gates must be different")

        if resolution < 2:
            raise ValueError("Resolution must be at least 2")

        if x_min == x_max or y_min == y_max:
            raise ValueError("Scan ranges must have nonzero width")

        base_voltages = np.array(
            [self.voltages[g] for g in self.gate_names],
            dtype=float,
        )

        x_values = np.linspace(
            x_min,
            x_max,
            resolution,
        )

        y_values = np.linspace(
            y_min,
            y_max,
            resolution,
        )

        xx, yy = np.meshgrid(
            x_values,
            y_values,
        )

        vg = np.broadcast_to(
            base_voltages,
            (resolution, resolution, len(self.gate_names)),
        ).copy()

        vg[:, :, self.gate_names.index(x_gate)] += xx

        vg[:, :, self.gate_names.index(y_gate)] += yy

        result = {
            "x_gate": x_gate,
            "y_gate": y_gate,
            "x_range": x_range,
            "y_range": y_range,
            "resolution": resolution,
        }

        sensor_model = self._charge_sensed_model()

        if sensor_model is not None:
            sensor_output, charge_states = sensor_model.charge_sensor_open(
                self.carrier_sign * vg
            )
            result["sensor_output"] = sensor_output
            result["charge_states"] = charge_states
            dx = np.linspace(x_min, x_max, resolution)
            dy = np.linspace(y_min, y_max, resolution)

            dz_dy, dz_dx = np.gradient(
                sensor_output,
                dy,
                dx,
                axis=(0, 1),
            )

            result["differentiated_signal"] = np.hypot(
                dz_dx,
                dz_dy,
            )
        else:
            charge_states = self.model.ground_state_open(self.carrier_sign * vg)
            result["charge_states"] = charge_states

        return result

    def scan_1d(self, gate: str, v_range: tuple, resolution: int):
        """
        Performs a 1D voltage sweep on a single gate.

        Args:
            gate: The name of the gate to sweep.
            v_range: A tuple (min_voltage, max_voltage) defining the voltage range for the sweep.
            resolution: The number of points in the sweep.

        Returns:
            A dictionary containing 1D sweep results, including gate voltages and simulation results.
        """
        if gate not in self.gate_names:
            raise ValueError(f"Gate '{gate}' not found in device configuration.")

        v_min, v_max = v_range

        if resolution < 2:
            raise ValueError("Resolution must be at least 2")

        if v_min == v_max:
            raise ValueError("Scan range must have nonzero width")

        base_voltages = np.array(
            [self.voltages[g] for g in self.gate_names],
            dtype=float,
        )

        vg = np.tile(
            base_voltages,
            (resolution, 1),
        )

        gate_index = self.gate_names.index(gate)

        sweep_voltages = np.linspace(
            v_min,
            v_max,
            resolution,
        )

        vg[:, gate_index] += sweep_voltages

        # Apply the scan to the target gate

        result = {"gate": gate, "v_range": v_range, "resolution": resolution}

        sweep_voltages = np.linspace(
            v_min,
            v_max,
            resolution,
        )

        sensor_model = self._charge_sensed_model()

        if sensor_model is not None:
            sensor_output, charge_states = sensor_model.charge_sensor_open(
                self.carrier_sign * vg
            )
            result["sensor_output"] = sensor_output
            result["charge_states"] = charge_states
            dz_dv = np.gradient(
                sensor_output,
                sweep_voltages,
                axis=0,
            )
            result["differentiated_signal"] = dz_dv
        else:
            charge_states = self.model.ground_state_open(self.carrier_sign * vg)
            result["charge_states"] = charge_states

        return result

    def scan_ray(self, start: dict[str, float], end: dict[str, float], resolution: int):
        """
        Performs a ray-based voltage scan between two points in 2D gate voltage space.

        Args:
            start: A dictionary with gate names as keys and starting voltages as values.
            end: A dictionary with gate names as keys and ending voltages as values.
            resolution: The number of points along the ray.

        Returns:
            A dictionary containing the ray sweep results, with gate voltages and simulation results.
        """
        # Validate that all gates in start and end are valid
        for gate in start:
            if gate not in self.gate_names:
                raise ValueError(f"Gate '{gate}' not found in device configuration.")
        for gate in end:
            if gate not in self.gate_names:
                raise ValueError(f"Gate '{gate}' not found in device configuration.")

        start_w_context = {
            conn: start.get(conn, self.voltages[conn]) for conn in self.gate_names
        }
        end_w_context = {
            conn: end.get(conn, self.voltages[conn]) for conn in self.gate_names
        }

        # Compute the voltage trajectory
        start_volts = np.array([start_w_context[conn] for conn in self.gate_names])
        end_volts = np.array([end_w_context[conn] for conn in self.gate_names])
        vg_all = np.linspace(start_volts, end_volts, resolution)

        vector = {
            connection: float(end_w_context[connection] - start_w_context[connection])
            for connection in self.gate_names
        }
        vector = {
            connection: component
            for connection, component in vector.items()
            if not bool(np.isclose(component, 0))
        }

        result = {"start": start, "end": end, "resolution": resolution}
        sensor_model = self._charge_sensed_model()

        if sensor_model is not None:
            sensor_output, charge_states = sensor_model.charge_sensor_open(
                self.carrier_sign * vg_all
            )
            result["sensor_output"] = sensor_output
            result["charge_states"] = charge_states
            t = np.linspace(0.0, 1.0, resolution)

            dz_dt = np.gradient(
                sensor_output,
                t,
                axis=0,
            )

            result["differentiated_signal"] = dz_dt
        else:
            charge_states = self.model.ground_state_open(self.carrier_sign * vg_all)
            result["charge_states"] = charge_states
        result["trajectory"] = vg_all  # Include the trajectory for inspection
        return result
