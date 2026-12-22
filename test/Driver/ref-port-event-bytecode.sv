// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/ref-port-event.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/ref-port-event.sv
