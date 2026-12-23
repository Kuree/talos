// RUN: talos -O1 --execution-tier=bytecode %S/input-port-net-driven-inside.sv -o %t
// RUN: %t | FileCheck %S/input-port-net-driven-inside.sv

// The bytecode tier of input-port-net-driven-inside.sv.
