// RUN: talos -O1 --execution-tier=bytecode %S/output-argument-property-bits.sv -o %t.exe
// RUN: %t.exe +value=3f +file=%t.txt | FileCheck %S/output-argument-property-bits.sv
