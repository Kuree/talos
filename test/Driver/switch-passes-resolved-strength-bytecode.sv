// RUN: talos -O1 --execution-tier=bytecode %S/switch-passes-resolved-strength.sv -o %t
// RUN: %t | FileCheck %S/switch-passes-resolved-strength.sv
