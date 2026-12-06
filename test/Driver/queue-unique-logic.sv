// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.12.1 (LRM lines 10903–10909) selects one entry for
// each distinct value. Leading X and Z bits distinguish two values here.
module top;
  logic [1:0] input_values[$] =
      '{2'bx1, 2'bz1, 2'bx1, 2'bz1, 2'b01, 2'b01};
  logic [1:0] values[$];
  int indices[$];
  int known[$] = '{7, -1, 7, 9, -1};
  int known_unique[$];
  logic [128:0] wide[$] =
      '{{1'bx, 128'd9}, {1'bz, 128'd9}, {1'bx, 128'd9}, {1'bx, 128'd10}};
  logic [128:0] wide_unique[$];

  logic [1:0] swapped[$], swapped_unique[$];
  string words[$], words_unique[$];
  int signs[$];
  int empty[$], empty_unique[$];
  typedef struct {
    logic [1:0] symbol;
    int payload;
  } entry_t;
  entry_t records[$] =
      '{'{2'bx1, 9}, '{2'bz1, 9}, '{2'bx1, 9}, '{2'bx1, 10}};
  entry_t unique_records[$];
  typedef logic [1:0] pair_t[2];
  pair_t arrays[$] =
      '{'{2'bx1, 2'b01}, '{2'bz1, 2'b01}, '{2'bx1, 2'b01}, '{2'bx1, 2'b10}};
  pair_t unique_arrays[$];
  real real_values[$] =
      '{0.0, $bitstoreal(64'h8000000000000000), $bitstoreal(64'h7ff8000000000001),
        $bitstoreal(64'h7ff8000000000001), 1.0};
  real real_unique[$];

  initial begin
    values = input_values.unique();
    indices = input_values.unique_index();
    known_unique = known.unique();
    repeat (4) begin
      wide.push_back({1'bx, 128'd9});
      wide.push_back({1'bz, 128'd9});
      wide.push_back({1'bx, 128'd9});
      wide.push_back({1'bx, 128'd10});
    end
    wide_unique = wide.unique();
    repeat (7) begin
      swapped.push_back(2'bxz);
      swapped.push_back(2'bzx);
      swapped.push_back(2'bx1);
      words.push_back("beta");
      words.push_back("alpha");
      words.push_back("gamma");
    end
    swapped_unique = swapped.unique();
    words_unique = words.unique();
    signs = known.unique() with (item < 0);
    empty_unique = empty.unique();
    unique_records = records.unique();
    unique_arrays = arrays.unique();
    real_unique = real_values.unique();
    $display("values=%0d %b,%b,%b", values.size(),
             values[0], values[1], values[2]);
    $display("indices=%0d %0d,%0d,%0d", indices.size(),
             indices[0], indices[1], indices[2]);
    $display("known=%0d %0d,%0d,%0d", known_unique.size(),
             known_unique[0], known_unique[1], known_unique[2]);
    $display("wide=%0d %b:%0d,%b:%0d,%b:%0d", wide_unique.size(),
             wide_unique[0][128], wide_unique[0][127:0],
             wide_unique[1][128], wide_unique[1][127:0],
             wide_unique[2][128], wide_unique[2][127:0]);
    $display("swapped=%0d %b,%b,%b", swapped_unique.size(),
             swapped_unique[0], swapped_unique[1], swapped_unique[2]);
    $display("words=%p signs=%0d:%0d,%0d empty=%0d", words_unique,
             signs.size(), signs[0], signs[1], empty_unique.size());
    $display("records=%0d %b:%0d,%b:%0d,%b:%0d", unique_records.size(),
             unique_records[0].symbol, unique_records[0].payload,
             unique_records[1].symbol, unique_records[1].payload,
             unique_records[2].symbol, unique_records[2].payload);
    $display("arrays=%0d %b:%b,%b:%b,%b:%b", unique_arrays.size(),
             unique_arrays[0][0], unique_arrays[0][1],
             unique_arrays[1][0], unique_arrays[1][1],
             unique_arrays[2][0], unique_arrays[2][1]);
    $display("real=%0d %016h,%016h,%016h,%016h", real_unique.size(),
             $realtobits(real_unique[0]), $realtobits(real_unique[1]),
             $realtobits(real_unique[2]), $realtobits(real_unique[3]));
    $finish;
  end
endmodule

// CHECK: values=3 x1,z1,01
// CHECK-NEXT: indices=3 0,1,4
// CHECK-NEXT: known=3 7,-1,9
// CHECK-NEXT: wide=3 x:9,z:9,x:10
// CHECK-NEXT: swapped=3 xz,zx,x1
// CHECK-NEXT: words='{"beta", "alpha", "gamma"} signs=2:7,-1 empty=0
// CHECK-NEXT: records=3 x1:9,z1:9,x1:10
// CHECK-NEXT: arrays=3 x1:01,z1:01,x1:10
// CHECK-NEXT: real=4 0000000000000000,7ff8000000000001,7ff8000000000001,3ff0000000000000
