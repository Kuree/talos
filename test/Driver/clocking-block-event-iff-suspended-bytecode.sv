// RUN: talos -O1 --execution-tier=bytecode %S/clocking-block-event-iff-suspended.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/clocking-block-event-iff-suspended.sv
