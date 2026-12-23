// RUN: talos -O1 --execution-tier=bytecode %S/sva-mixed-end-strength.sv -o %t
// RUN: %t | FileCheck %S/sva-mixed-end-strength.sv
