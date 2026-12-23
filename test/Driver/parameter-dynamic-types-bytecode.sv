// RUN: talos -O1 --execution-tier=bytecode %S/parameter-dynamic-types.sv -o %t
// RUN: %t | FileCheck %S/parameter-dynamic-types.sv
