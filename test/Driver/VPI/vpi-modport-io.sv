// RUN: %target_clang %target_pic -c %S/Inputs/vpi-modport-io.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read --two-state -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

package LinkTypes;
  typedef logic [7:0] Payload;
  typedef struct packed {
    Payload value;
  } Packet;
endpackage

interface Link;
  logic ready;
  LinkTypes::Packet data;
  modport sender(output .payload(data), input ready);
  modport receiver(input .payload(data), output ready);
endinterface

module top;
  Link link();
  import "DPI-C" context function void inspect_views();
  initial inspect_views();
endmodule

// CHECK: interface top.link
// CHECK-DAG: view sender
// CHECK-DAG:   sender payload direction=2 owner=same signal=top.link.data
// CHECK-DAG:   sender ready direction=1 owner=same signal=top.link.ready
// CHECK-DAG: view receiver
// CHECK-DAG:   receiver payload direction=1 owner=same signal=top.link.data
// CHECK-DAG:   receiver ready direction=2 owner=same signal=top.link.ready
