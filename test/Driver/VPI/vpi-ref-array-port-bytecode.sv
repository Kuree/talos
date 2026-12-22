// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --vpi=full --execution-tier=bytecode -O1 %S/vpi-ref-array-port.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/vpi-ref-array-port.sv
