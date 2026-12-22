// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-method-of-returned-object.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-method-of-returned-object.sv
