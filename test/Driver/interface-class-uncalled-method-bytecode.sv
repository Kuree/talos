// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/interface-class-uncalled-method.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/interface-class-uncalled-method.sv
