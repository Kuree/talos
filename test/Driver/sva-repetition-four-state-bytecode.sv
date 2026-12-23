// RUN: talos -O0 --execution-tier=bytecode %S/sva-repetition-four-state.sv -o %t
// RUN: %t | FileCheck %S/sva-repetition-four-state.sv
