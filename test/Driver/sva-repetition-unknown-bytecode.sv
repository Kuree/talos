// RUN: talos -O1 --execution-tier=bytecode %S/sva-repetition-unknown.sv -o %t
// RUN: %t | FileCheck %S/sva-repetition-unknown.sv
