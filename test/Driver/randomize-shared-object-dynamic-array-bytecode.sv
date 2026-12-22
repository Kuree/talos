// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/randomize-shared-object-dynamic-array.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/randomize-shared-object-dynamic-array.sv
