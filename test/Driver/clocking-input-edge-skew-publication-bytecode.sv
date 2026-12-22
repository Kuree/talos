// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-input-edge-skew-publication.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-input-edge-skew-publication.sv
