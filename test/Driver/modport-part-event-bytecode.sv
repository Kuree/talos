// RUN: talos -O1 --execution-tier=bytecode %S/modport-part-event.sv -o %t
// RUN: %t | FileCheck %S/modport-part-event.sv --implicit-check-not=r
