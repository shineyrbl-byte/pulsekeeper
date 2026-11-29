# 🫀 Pulsekeeper

A safety-critical infusion pump controller for **QNX 8.0**, built to show what a real-time microkernel guarantees:
a 1 kHz control loop driven by timer pulses, a `/dev/pump` resource manager, sensor data over message passing,
a driver you can `kill -9` mid-infusion without losing the patient's dose, and adaptive partitioning that keeps the
control loop on time while another process hogs the CPU.

Work in progress for the QNX Global Hackathon 2026 (Robotics & Medical). Simulation only: not a medical device.
