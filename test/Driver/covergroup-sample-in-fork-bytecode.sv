// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/covergroup-sample-in-fork.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/covergroup-sample-in-fork.sv
