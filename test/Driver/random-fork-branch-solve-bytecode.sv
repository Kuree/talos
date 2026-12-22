// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/random-fork-branch-solve.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/random-fork-branch-solve.sv
