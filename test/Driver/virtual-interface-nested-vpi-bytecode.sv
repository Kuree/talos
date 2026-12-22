// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 --vpi=full %S/virtual-interface-nested-vpi.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/virtual-interface-nested-vpi.sv
