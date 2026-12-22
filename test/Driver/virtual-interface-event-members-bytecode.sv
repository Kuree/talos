// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/virtual-interface-event-members.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/virtual-interface-event-members.sv
