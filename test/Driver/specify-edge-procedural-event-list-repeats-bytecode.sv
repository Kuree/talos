// RUN: talos -O1 --execution-tier=bytecode %S/specify-edge-procedural-event-list-repeats.sv -o %t
// RUN: %t | FileCheck %S/specify-edge-procedural-event-list-repeats.sv
