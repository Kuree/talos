// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/constraint-local-scope-same-class.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/constraint-local-scope-same-class.sv
