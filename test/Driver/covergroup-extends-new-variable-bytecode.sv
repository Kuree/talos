// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/covergroup-extends-new-variable.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/covergroup-extends-new-variable.sv
