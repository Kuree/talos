// RUN: talos -O1 --execution-tier=bytecode %S/modport-net-part.sv -o %t
// RUN: %t | FileCheck %S/modport-net-part.sv

// The bytecode tier of modport-net-part.sv.
