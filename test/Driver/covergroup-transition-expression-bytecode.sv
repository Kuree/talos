// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/covergroup-transition-expression.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/covergroup-transition-expression.sv
