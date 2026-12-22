// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-array-query-method.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-array-query-method.sv
