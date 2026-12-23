// RUN: talos -O1 --execution-tier=bytecode %S/virtual-interface-port-element.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/virtual-interface-port-element.sv
