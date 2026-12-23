// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-list.sv -o %t
// RUN: %t | FileCheck %S/clocking-block-event-list.sv
