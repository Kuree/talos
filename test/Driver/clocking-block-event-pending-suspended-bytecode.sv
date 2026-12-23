// The bytecode twin of clocking-block-event-pending-suspended.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-pending-suspended.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-pending-suspended.sv
