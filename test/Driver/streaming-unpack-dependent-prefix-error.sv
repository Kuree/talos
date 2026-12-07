// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s

// IEEE 1800-2023 11.4.14.3 (lrm-2023.txt:18823–18828) requires an error
// when the supplied stream cannot fill the targets. No tried prefix may
// publish its header, length, payload, or checksum.
// CHECK-DAG: streaming assignment source has too few bits
// CHECK-DAG: after=77:2:23:11:88
module top;
  byte unsigned header = 8'h77;
  byte unsigned length = 2;
  byte unsigned checksum = 8'h88;
  byte unsigned payload[$] = '{8'h11, 8'h23};
  byte unsigned invalid[$] = '{8'haa, 8'hbb, 8'hcc, 8'hdd};

  initial {<<byte{header, length, payload with [0 +: length], checksum}} = invalid;
  final $display("after=%02h:%0d:%02h:%02h:%02h", header, length,
                 payload[1], payload[0], checksum);
endmodule
