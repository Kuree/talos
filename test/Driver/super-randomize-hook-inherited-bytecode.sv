// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/super-randomize-hook-inherited.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/super-randomize-hook-inherited.sv
