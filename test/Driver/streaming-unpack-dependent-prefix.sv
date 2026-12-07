// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 11.4.14.2–11.4.14.4 (lrm-2023.txt:18797–18810,
// 18823–18828, 18886–18891) reverses the consumed prefix and lets the
// payload length refer to a field decoded before that payload.
// CHECK: header=a1 len=2 payload='{225, 226} crc=c1
// CHECK-NEXT: header=a2 len=3 payload='{241, 242, 243} crc=c2
// CHECK-NEXT: header=02 len=1 payload='{228} crc=c0
// CHECK-NEXT: remaining=1:a7
// CHECK-NEXT: header=a1 len=2 payload='{225, 226} crc=c1
// CHECK-NEXT: remaining=0
// CHECK-NEXT: wide=c100:2:beef:cafe:9000

class Packet;
  byte unsigned header;
  byte unsigned len;
  byte unsigned payload[];
  byte unsigned crc;
endclass

module top;
  Packet p;
  byte unsigned stream[$];
  shortint unsigned word_header, word_count, word_tail;
  shortint unsigned words[$], wordstream[$];

  task automatic receive();
    {<<byte{p.header, p.len, p.payload with [0 +: p.len], p.crc}} = stream;
    $display("header=%02h len=%0d payload=%p crc=%02h", p.header, p.len,
             p.payload, p.crc);
    stream = stream[p.len + 3 : $];
  endtask

  initial begin
    p = new;
    stream = '{8'hc1, 8'he2, 8'he1, 2, 8'ha1,
               8'hc2, 8'hf3, 8'hf2, 8'hf1, 3, 8'ha2};
    receive();
    receive();
    p = new;
    stream = '{8'hc0, 8'he4, 1, 2, 8'ha7};
    receive();
    $display("remaining=%0d:%02h", stream.size(), stream[0]);
    p = new;
    stream = '{8'hc1, 8'he2, 8'he1, 2, 8'ha1};
    receive();
    $display("remaining=%0d", stream.size());

    wordstream = '{16'h9000, 16'hcafe, 16'hbeef, 2, 16'hc100, 16'hffff};
    {<<16{word_header, word_count, words with [0 +: word_count], word_tail}} =
        wordstream;
    $display("wide=%04h:%0d:%04h:%04h:%04h", word_header, word_count,
             words[0], words[1], word_tail);
    $finish;
  end
endmodule
