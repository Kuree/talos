// RUN: talos -O1 -Wno-seq-no-match --execution-tier=bytecode %S/assertion-clocking-block-iff.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/assertion-clocking-block-iff.sv
