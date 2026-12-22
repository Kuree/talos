// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-class-covergroup.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/vpi-class-covergroup.sv
