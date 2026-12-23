// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/functional-packed-formal-default.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/functional-packed-formal-default.sv
