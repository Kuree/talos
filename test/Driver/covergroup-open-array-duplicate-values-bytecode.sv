// RUN: talos -O1 --execution-tier=bytecode %S/covergroup-open-array-duplicate-values.sv -o %t
// RUN: %t | FileCheck %S/covergroup-open-array-duplicate-values.sv
