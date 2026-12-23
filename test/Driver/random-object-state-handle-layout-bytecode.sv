// RUN: talos -O1 --execution-tier=bytecode %S/random-object-state-handle-layout.sv -o %t
// RUN: %t | FileCheck %S/random-object-state-handle-layout.sv
