// XFAIL: *
// Upstream Slang v11.0 has no decryption or protected-source redaction API.
// Keep this source case visible without downstream Slang patches.
// RUN: %talos -emit-talos %s | talos-opt --verify-each | FileCheck %s --check-prefix=IR
// RUN: %talos -O0 %s -o %t
// RUN: %t | FileCheck %s --check-prefix=OUTPUT

// IEEE 1800-2017 34.2 requires at least eight levels of nesting, and 34.3.2
// requires decrypted replacement text to be preprocessed recursively. Exact
// raw byte counts allow inner cleartext pragma spellings inside outer blocks.
`pragma protect data_method="x-caesar", data_keyname="rot13"
`pragma protect encoding=(enctype="raw", bytes=1381), begin_protected
`pragma protect data_block
`centzn cebgrpg qngn_zrgubq="k-pnrfne", qngn_xrlanzr="ebg13"
`centzn cebgrpg rapbqvat=(rapglcr="enj", olgrf=1197), ortva_cebgrpgrq
`centzn cebgrpg qngn_oybpx
`pragma protect data_method="x-caesar", data_keyname="rot13"
`pragma protect encoding=(enctype="raw", bytes=1013), begin_protected
`pragma protect data_block
`centzn cebgrpg qngn_zrgubq="k-pnrfne", qngn_xrlanzr="ebg13"
`centzn cebgrpg rapbqvat=(rapglcr="enj", olgrf=830), ortva_cebgrpgrq
`centzn cebgrpg qngn_oybpx
`pragma protect data_method="x-caesar", data_keyname="rot13"
`pragma protect encoding=(enctype="raw", bytes=647), begin_protected
`pragma protect data_block
`centzn cebgrpg qngn_zrgubq="k-pnrfne", qngn_xrlanzr="ebg13"
`centzn cebgrpg rapbqvat=(rapglcr="enj", olgrf=464), ortva_cebgrpgrq
`centzn cebgrpg qngn_oybpx
`pragma protect data_method="x-caesar", data_keyname="rot13"
`pragma protect encoding=(enctype="raw", bytes=281), begin_protected
`pragma protect data_block
`centzn cebgrpg qngn_zrgubq="k-pnrfne", qngn_xrlanzr="ebg13"
`centzn cebgrpg rapbqvat=(rapglcr="enj", olgrf=99), ortva_cebgrpgrq
`centzn cebgrpg qngn_oybpx
module protected_nested;
  initial begin
    $display("PROTECT_NESTED_OK");
    $finish;
  end
endmodule

`centzn cebgrpg raq_cebgrpgrq

`pragma protect end_protected

`centzn cebgrpg raq_cebgrpgrq

`pragma protect end_protected

`centzn cebgrpg raq_cebgrpgrq

`pragma protect end_protected

`centzn cebgrpg raq_cebgrpgrq

`pragma protect end_protected

// IR: talos.sv.symbol.definition @{{[^ ]+}} <{{.*}}name = "protected_nested"
// IR-NOT: qngn_oybpx
// OUTPUT: PROTECT_NESTED_OK
