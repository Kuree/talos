// RUN: talos -O1 --execution-tier=bytecode %S/event-aggregate-input-port.sv -o %t
// RUN: %t | FileCheck %S/event-aggregate-input-port.sv

// The bytecode twin of event-aggregate-input-port.sv (IEEE 1800-2023 6.17,
// 15.5, 23.3.3).
