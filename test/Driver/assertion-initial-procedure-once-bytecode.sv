// RUN: talos -O1 -Wno-seq-no-match --execution-tier=bytecode %S/assertion-initial-procedure-once.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/assertion-initial-procedure-once.sv
