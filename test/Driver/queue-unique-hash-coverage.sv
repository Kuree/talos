// RUN: talos --std=1800-2023 -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.12.1 (LRM lines 10903–10909) selects one entry per
// distinct key, including when a with clause supplies that key.
module top;
  int entries[$];
  int distinct[$], indices[$], signs[$], sign_indices[$];
  string words[$] = '{"b", "a", "b", "c"};
  string distinct_words[$];
  initial begin
    repeat (7) begin
      entries.push_back(7);
      entries.push_back(-1);
      entries.push_back(9);
      entries.push_back(7);
    end
    distinct = entries.unique();
    indices = entries.unique_index();
    signs = entries.unique() with (item < 0);
    sign_indices = entries.unique_index() with (item < 0);
    distinct_words = words.unique();
    $display("distinct=%0d:%0d,%0d,%0d", distinct.size(),
             distinct[0], distinct[1], distinct[2]);
    $display("indices=%0d:%0d,%0d,%0d", indices.size(),
             indices[0], indices[1], indices[2]);
    $display("signs=%0d:%0d,%0d sign-indices=%0d:%0d,%0d", signs.size(),
             signs[0], signs[1], sign_indices.size(), sign_indices[0],
             sign_indices[1]);
    $display("small-words=%p", distinct_words);
    $finish;
  end
endmodule

// CHECK: distinct=3:7,-1,9
// CHECK-NEXT: indices=3:0,1,2
// CHECK-NEXT: signs=2:7,-1 sign-indices=2:0,1
// CHECK-NEXT: small-words='{"b", "a", "c"}
