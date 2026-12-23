// RUN: talos -O1 --execution-tier=bytecode %S/clock-through-inout-port.sv -o %t
// RUN: %t | FileCheck %S/clock-through-inout-port.sv
