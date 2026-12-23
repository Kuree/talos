// RUN: %target_clang %target_pic -c %S/Inputs/vpi-ref-port-element.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=native -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines
// RUN: talos --vpi=read --execution-tier=bytecode -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

// The vpiDirection of a ref port is vpiRef and its vpiLowConn is a ref obj,
// also where the port is connected to an element of an array or a member of a
// structure (IEEE 1800-2023 37.14, 37.15).
module leaf(ref int r);
endmodule
module bits(ref logic [7:0] r);
endmodule
module middle(ref int q[2]);
  leaf inner(q[1]);
endmodule

module top;
  int whole;
  int m[2][2];
  struct { int k; logic [7:0] f; } s;
  leaf all(whole);
  leaf element(m[0][1]);
  bits member(s.f);
  middle through(m[1]);
  import "DPI-C" context function void inspect_port(string path);
  initial begin
    whole = 7;
    m[0][1] = 2;
    m[1][1] = 3;
    s.f = 8'h5x;
    inspect_port("top.all");
    inspect_port("top.element");
    inspect_port("top.member");
    inspect_port("top.through.inner");
  end
endmodule

// CHECK: top.all direction=ref low=vpiRefObj top.all.r size=32 typespec=vpiIntTypespec value=00000000000000000000000000000111
// CHECK-NEXT: top.element direction=ref low=vpiRefObj top.element.r size=32 typespec=vpiIntTypespec value=00000000000000000000000000000010
// CHECK-NEXT: top.member direction=ref low=vpiRefObj top.member.r size=8 typespec=vpiLogicTypespec value=0101xxxx
// CHECK-NEXT: top.through.inner direction=ref low=vpiRefObj top.through.inner.r size=32 typespec=vpiIntTypespec value=00000000000000000000000000000011
