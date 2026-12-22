// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-function-nested-object.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-function-nested-object.sv
