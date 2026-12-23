// The bytecode twin of clocking-block-event-suspended.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-suspended.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-suspended.sv
