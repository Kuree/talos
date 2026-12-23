// RUN: talos --std=1800-2023 --execution-tier=bytecode -O1 %S/clocking-virtual-interface-drive-other-clock.sv -o %t.exe
// RUN: %t.exe | FileCheck %S/clocking-virtual-interface-drive-other-clock.sv
