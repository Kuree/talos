// RUN: rm -rf %t && mkdir %t
// RUN: talos -O0 --execution-tier=bytecode -DCONTROL %S/sva-automaton-counters.sv -o %t/control
// RUN: %t/control | FileCheck %S/sva-automaton-counters.sv
// RUN: talos -O0 --execution-tier=bytecode %S/sva-automaton-counters.sv -o %t/plain
// RUN: %t/plain | FileCheck %S/sva-automaton-counters.sv
