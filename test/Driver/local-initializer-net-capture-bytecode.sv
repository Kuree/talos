// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/local-initializer-net-capture.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/local-initializer-net-capture.sv
