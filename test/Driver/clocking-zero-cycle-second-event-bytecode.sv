// The bytecode twin of clocking-zero-cycle-second-event.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-zero-cycle-second-event.sv -o %t
// RUN: %t | FileCheck %S/clocking-zero-cycle-second-event.sv
