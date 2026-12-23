// RUN: talos -O1 --execution-tier=bytecode %S/clocking-skew-edge-element-clock.sv -o %t
// RUN: %t | FileCheck %S/clocking-skew-edge-element-clock.sv
