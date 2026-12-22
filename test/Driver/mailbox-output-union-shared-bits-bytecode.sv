// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A blocking mailbox get or peek into a 2-state member of an untagged union
// clears the X and Z bits that a 4-state member left in the shared storage
// (IEEE 1800-2023 6.11.2, 7.3, 15.4.5, 15.4.7).
module top;
  typedef union { bit m; bit [7:0] q; } inner_t;
  union { logic [15:0] w; inner_t a [2]; bit [7:0] b [2]; } u;
  mailbox #(bit [7:0]) bytes = new;
  mailbox #(bit) bits = new;
  mailbox any = new;
  int i;
  initial begin
    // The process waits, and the index selects the output before the wait.
    // CHECK: 10100101xxxxxxxx
    u.w = 'x;
    i = 1;
    fork
      bytes.get(u.b[i]);
      begin
        #1 i = 0;
        #1 bytes.put(8'ha5);
      end
    join
    $display("%b", u.w);
    // CHECK-NEXT: xxxxxxx1xxxxxxxx
    u.w = 'x;
    bits.put(1);
    bits.peek(u.a[1].m);
    $display("%b", u.w);
    // CHECK-NEXT: zzzzzzzzzzzzzzz1
    u.w = 'z;
    bits.get(u.a[i].m);
    $display("%b", u.w);
    // CHECK-NEXT: 00111100xxxxxxxx
    u.w = 'x;
    i = 1;
    any.put(8'h3c);
    any.peek(u.b[i]);
    $display("%b", u.w);
    // CHECK-NEXT: xxxxxxxx00111100
    u.w = 'x;
    any.get(u.a[0].q);
    $display("%b", u.w);
  end
endmodule
