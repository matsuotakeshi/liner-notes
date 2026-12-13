# Liner Notes BBS v0.78 候補 — 32bit x86版の導入条件

## FreeBSD 14 i386

局間リンクを運用する場合は、FreeBSD Portsの次の3パッケージを組み合わせて使用してください。配布用manifestに記載されたサイズとSHA-256をそれぞれ照合してください。

| パッケージ | Ports origin | 版 |
| --- | --- | --- |
| openssl | security/openssl | 3.5.10_1,1 |
| python312 | lang/python312 | 3.12.16_1 |
| py312-cryptography | security/py-cryptography | 50.0.2_1,1 |

局間リンクの対象構成では、Pythonの `_ssl` とcryptographyの双方がPortsのOpenSSL 3.5.10を読み込みます。局間リンクにbase OpenSSLを使う構成は対象外です。BBS本体とmemberctlは引き続きbaseのlibcryptoを使用します。

## Debian 12 i386

Bookworm標準環境での導入対象は本体・Web・局間リンクです。任意の追加パッケージ `liner-notes-apparmor` はAppArmor 4.0以上を要求します。Bookworm標準のAppArmor 3.0.8ではAPTがこの追加パッケージの導入を拒否します。Debian 12 i386での追加ポリシーのEnforce動作は未検証です。

## openSUSE Tumbleweed i586

v0.78の配布対象は新規導入です。openSUSE Tumbleweed i586での旧版v0.76.4からv0.78への更新は未検証です。v0.77からの更新もこの受入範囲に含みません。再導入、削除後の復元と局間リンクの確認結果は同一SHAの受入票を参照してください。追加AppArmor RPMの導入と実サービスへの強制適用は別々に判定します。
