// RUN: talos -O1 --execution-tier=bytecode %S/sva-decided-attempt.sv -o %t
// RUN: %t | FileCheck %S/sva-decided-attempt.sv
