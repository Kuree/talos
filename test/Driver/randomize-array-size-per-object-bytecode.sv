// RUN: talos -O1 --execution-tier=bytecode %S/randomize-array-size-per-object.sv -o %t
// RUN: %t | FileCheck %S/randomize-array-size-per-object.sv
