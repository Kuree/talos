// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/force-clocking-output-net.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/force-clocking-output-net.sv
