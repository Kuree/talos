// The bytecode twin of clocking-block-event-virtual-same-step.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-virtual-same-step.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-virtual-same-step.sv
