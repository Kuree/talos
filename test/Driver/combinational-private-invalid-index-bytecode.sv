// RUN: rm -rf %t && mkdir -p %t
// RUN: talos -O1 --execution-tier=bytecode -Wno-multiple-always-assigns %S/combinational-private-invalid-index.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/combinational-private-invalid-index.sv
