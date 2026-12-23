// The bytecode twin of clocking-block-event-list-virtual.sv.
// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-list-virtual.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-list-virtual.sv
