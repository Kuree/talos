// RUN: talos --std=1800-2023 --execution-tier=bytecode -O1 %S/event-port-element-nested-input.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/event-port-element-nested-input.sv
