// RUN: talos -O1 --execution-tier=bytecode %S/disable-block-of-deferred-assertion.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/disable-block-of-deferred-assertion.sv
