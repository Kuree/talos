// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/covergroup-unlabeled-items.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/covergroup-unlabeled-items.sv
