// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/clocking-blocks-publish-together.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/clocking-blocks-publish-together.sv
