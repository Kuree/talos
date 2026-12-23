// RUN: talos -O1 --execution-tier=bytecode %S/procedural-assertion-instances.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/procedural-assertion-instances.sv
