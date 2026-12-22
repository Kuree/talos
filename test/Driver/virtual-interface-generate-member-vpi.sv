// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 --vpi=full %S/virtual-interface-generate-member.sv -o %t/native
// RUN: %t/native | FileCheck %S/virtual-interface-generate-member.sv
