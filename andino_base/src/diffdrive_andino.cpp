// BSD 3-Clause License
//
// Copyright (c) 2023, Ekumen Inc.
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this
//    list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its
//    contributors may be used to endorse or promote products derived from
//    this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#include "andino_base/diffdrive_andino.h"

#include <hardware_interface/types/hardware_interface_type_values.hpp>
#include <pluginlib/class_list_macros.hpp>

namespace andino_base {

hardware_interface::CallbackReturn DiffDriveAndino::on_init(const hardware_interface::HardwareInfo& info) {
  if (hardware_interface::SystemInterface::on_init(info) != hardware_interface::CallbackReturn::SUCCESS) {
    return hardware_interface::CallbackReturn::ERROR;
  }

  RCLCPP_INFO(logger_, "On init...");

  config_.left_wheel_name = info_.hardware_parameters[kLeftWheelNameParam];
  RCLCPP_DEBUG(logger_, (kLeftWheelNameParam + static_cast<std::string>(": ") + config_.left_wheel_name).c_str());
  config_.right_wheel_name = info_.hardware_parameters[kRightWheelNameParam];
  RCLCPP_DEBUG(logger_, (kRightWheelNameParam + static_cast<std::string>(": ") + config_.right_wheel_name).c_str());
  config_.serial_device = info_.hardware_parameters[kSerialDeviceParam];
  RCLCPP_DEBUG(logger_, (kSerialDeviceParam + static_cast<std::string>(": ") + config_.serial_device).c_str());
  config_.baud_rate = std::stoi(info_.hardware_parameters[kBaudRateParam]);
  RCLCPP_DEBUG(logger_,
               (kBaudRateParam + static_cast<std::string>(": ") + info_.hardware_parameters[kBaudRateParam]).c_str());
  config_.timeout = std::stoi(info_.hardware_parameters[kTimeoutParam]);
  RCLCPP_DEBUG(logger_,
               (kTimeoutParam + static_cast<std::string>(": ") + info_.hardware_parameters[kTimeoutParam]).c_str());
  config_.enc_ticks_per_rev = std::stoi(info_.hardware_parameters[kEncTicksPerRevParam]);
  RCLCPP_DEBUG(logger_,
               (kEncTicksPerRevParam + static_cast<std::string>(": ") + info_.hardware_parameters[kEncTicksPerRevParam])
                   .c_str());

  // The IMU read divisor is optional, so fall back to the default when it isn't configured.
  const auto imu_read_divisor = info_.hardware_parameters.find(kImuReadDivisorParam);
  if (imu_read_divisor != info_.hardware_parameters.end() && !imu_read_divisor->second.empty()) {
    config_.imu_read_divisor = std::stoi(imu_read_divisor->second);
    if (config_.imu_read_divisor < 1) {
      RCLCPP_FATAL(logger_, "%s must be greater than or equal to 1.", kImuReadDivisorParam.c_str());
      return hardware_interface::CallbackReturn::ERROR;
    }
  }
  RCLCPP_DEBUG(
      logger_,
      (kImuReadDivisorParam + static_cast<std::string>(": ") + std::to_string(config_.imu_read_divisor)).c_str());

  for (const hardware_interface::ComponentInfo& joint : info.joints) {
    // DiffDriveAndino has exactly two states and one command interface on each joint
    if (joint.command_interfaces.size() != 1) {
      RCLCPP_FATAL(logger_, "Joint '%s' has %zu command interfaces found. 1 expected.", joint.name.c_str(),
                   joint.command_interfaces.size());
      return hardware_interface::CallbackReturn::ERROR;
    }
    if (joint.state_interfaces.size() != 2) {
      RCLCPP_FATAL(logger_, "Joint '%s' has %zu state interfaces found. 1 expected.", joint.name.c_str(),
                   joint.state_interfaces.size());
      return hardware_interface::CallbackReturn::ERROR;
    }
  }

  // Set up the wheels
  left_wheel_.Setup(config_.left_wheel_name, config_.enc_ticks_per_rev);
  right_wheel_.Setup(config_.right_wheel_name, config_.enc_ticks_per_rev);

  RCLCPP_INFO(logger_, "Finished On init.");

  return hardware_interface::CallbackReturn::SUCCESS;
}

hardware_interface::CallbackReturn DiffDriveAndino::on_configure(const rclcpp_lifecycle::State& /*previous_state*/) {
  RCLCPP_INFO(logger_, "On configure...");

  // Set up communication with the microcontroller.
  serial_mcu_.setup(config_.serial_device, config_.baud_rate, config_.timeout);

  // Check for the IMU once the serial port is open. When it is missing, the IMU interfaces are
  // still exported but keep their default (identity orientation) values.
  imu_available_ = serial_mcu_.is_imu_available();
  imu_data_.orientation[3] = 1.0;
  if (imu_available_) {
    RCLCPP_INFO(logger_, "IMU sensor detected.");
  } else {
    RCLCPP_WARN(logger_, "No IMU sensor detected. IMU readings will stay at their defaults.");
  }

  RCLCPP_INFO(logger_, "Finished Configuration");

  return hardware_interface::CallbackReturn::SUCCESS;
}

std::vector<hardware_interface::StateInterface> DiffDriveAndino::export_state_interfaces() {
  // We need to set up a position and a velocity interface for each wheel
  std::vector<hardware_interface::StateInterface> state_interfaces;

  // TODO(francocipollone): Probably we could use the information obtained via info_ variable about the joint name
  // directly.
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(left_wheel_.name_, hardware_interface::HW_IF_VELOCITY, &left_wheel_.vel_));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(left_wheel_.name_, hardware_interface::HW_IF_POSITION, &left_wheel_.pos_));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(right_wheel_.name_, hardware_interface::HW_IF_VELOCITY, &right_wheel_.vel_));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(right_wheel_.name_, hardware_interface::HW_IF_POSITION, &right_wheel_.pos_));

  // IMU sensor interfaces.
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "orientation.x", &imu_data_.orientation[0]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "orientation.y", &imu_data_.orientation[1]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "orientation.z", &imu_data_.orientation[2]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "orientation.w", &imu_data_.orientation[3]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "angular_velocity.x", &imu_data_.angular_velocity[0]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "angular_velocity.y", &imu_data_.angular_velocity[1]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "angular_velocity.z", &imu_data_.angular_velocity[2]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "linear_acceleration.x", &imu_data_.linear_acceleration[0]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "linear_acceleration.y", &imu_data_.linear_acceleration[1]));
  state_interfaces.emplace_back(
      hardware_interface::StateInterface(kImuSensorName, "linear_acceleration.z", &imu_data_.linear_acceleration[2]));

  return state_interfaces;
}

std::vector<hardware_interface::CommandInterface> DiffDriveAndino::export_command_interfaces() {
  // We need to set up a velocity command interface for each wheel

  std::vector<hardware_interface::CommandInterface> command_interfaces;

  command_interfaces.emplace_back(
      hardware_interface::CommandInterface(left_wheel_.name_, hardware_interface::HW_IF_VELOCITY, &left_wheel_.cmd_));
  command_interfaces.emplace_back(
      hardware_interface::CommandInterface(right_wheel_.name_, hardware_interface::HW_IF_VELOCITY, &right_wheel_.cmd_));

  return command_interfaces;
}

hardware_interface::CallbackReturn DiffDriveAndino::on_activate(const rclcpp_lifecycle::State& /* previous_state */) {
  RCLCPP_INFO(logger_, "On activate...");
  RCLCPP_INFO(logger_, "Finished Activation");

  return hardware_interface::CallbackReturn::SUCCESS;
}

hardware_interface::CallbackReturn DiffDriveAndino::on_deactivate(const rclcpp_lifecycle::State& /* previous_state */) {
  RCLCPP_INFO(logger_, "On deactivate...");
  RCLCPP_INFO(logger_, "Finished Deactivation");

  return hardware_interface::CallbackReturn::SUCCESS;
}

hardware_interface::return_type DiffDriveAndino::read(const rclcpp::Time& /* time */, const rclcpp::Duration& period) {
  const double delta_secs = period.seconds();

  if (!serial_mcu_.is_connected()) {
    RCLCPP_ERROR(logger_, "MCU is not connected.");
    return hardware_interface::return_type::ERROR;
  }

  // The IMU reply also carries the encoders, so it replaces the encoder read on those cycles.
  SerialMcu::EncodersData encoders;
  if (imu_available_ && (read_cycle_ % static_cast<std::uint64_t>(config_.imu_read_divisor) == 0)) {
    const SerialMcu::EncodersAndImuData encoders_and_imu = serial_mcu_.read_encoders_and_imu();
    encoders = encoders_and_imu.encoders_data;
    imu_data_ = encoders_and_imu.imu_data;
  } else {
    encoders = serial_mcu_.read_encoders();
  }
  ++read_cycle_;

  left_wheel_.enc_ = encoders[0];
  right_wheel_.enc_ = encoders[1];

  const double left_pos_prev = left_wheel_.pos_;
  left_wheel_.pos_ = left_wheel_.Angle();
  left_wheel_.vel_ = (left_wheel_.pos_ - left_pos_prev) / delta_secs;

  const double right_pos_prev = right_wheel_.pos_;
  right_wheel_.pos_ = right_wheel_.Angle();
  right_wheel_.vel_ = (right_wheel_.pos_ - right_pos_prev) / delta_secs;

  return hardware_interface::return_type::OK;
}

hardware_interface::return_type DiffDriveAndino::write(const rclcpp::Time& /* time */,
                                                       const rclcpp::Duration& /* period */) {
  if (!serial_mcu_.is_connected()) {
    RCLCPP_ERROR(logger_, "MCU is not connected.");
    return hardware_interface::return_type::ERROR;
  }

  // The command is in rad/sec (rps), we need to convert it to ticks/sec (tps)
  // Using the rads per tick(rpt) of the motor information
  // Formula: ticks/sec = rads/sec / rads/tick

  const int left_value_target = static_cast<int>(left_wheel_.cmd_ / left_wheel_.rads_per_tick_);
  const int right_value_target = static_cast<int>(right_wheel_.cmd_ / right_wheel_.rads_per_tick_);
  serial_mcu_.set_motors_speed(left_value_target, right_value_target);

  return hardware_interface::return_type::OK;
}

}  // namespace andino_base

PLUGINLIB_EXPORT_CLASS(andino_base::DiffDriveAndino, hardware_interface::SystemInterface)
