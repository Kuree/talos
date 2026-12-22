// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=bytecode -O1 %S/nba-union-member-nested-select.sv -o %t/bytecode
// RUN: %t/bytecode | FileCheck %S/nba-union-member-nested-select.sv
