// RUN: talos -O1 --execution-tier=bytecode %S/covergroup-transition-array-repetition.sv -o %t
// RUN: not %t 2>&1 | FileCheck %S/covergroup-transition-array-repetition.sv
