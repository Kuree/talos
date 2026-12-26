// The bytecode twin of clocking-second-event-same-step.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-second-event-same-step.sv -o %t
// RUN: %t | FileCheck %S/clocking-second-event-same-step.sv
