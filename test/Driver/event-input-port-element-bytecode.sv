// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/event-input-port-element.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/event-input-port-element.sv
