#!/usr/bin/env bash
# QQ 音乐扫码登录链路自检：只验证不需要人扫码的三段。
# 1) ptqrshow 发二维码 + 种 qrsig
# 2) hash33(qrsig) 当 ptqrtoken 轮询，应返回 ptuiCB('66'...) = 未扫描
# 3) QQConnectLogin.LoginServer/QQLogin 模块存在（假 code 应被拒成 req.code=1000）
set -uo pipefail
cd "$(dirname "$0")/.."
UA='Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36'
fail() { echo "SMOKE FAIL: $*" >&2; exit 1; }

rm -f jar.txt qr.png
code=$(curl -sS -c jar.txt -o qr.png -w '%{http_code}' -A "$UA" -e 'https://xui.ptlogin2.qq.com/' \
  'https://ssl.ptlogin2.qq.com/ptqrshow?appid=716027609&e=2&l=M&s=3&d=72&v=4&t=0.123456&daid=383&pt_3rd_aid=100497308') || fail "ptqrshow 请求失败"
[ "$code" = "200" ] || fail "ptqrshow http=$code"
head -c 8 qr.png | od -An -tx1 | grep -q '89 50 4e 47' || fail "ptqrshow 没返回 PNG"

SIG=$(awk '$6=="qrsig"{print $7}' jar.txt)
[ -n "$SIG" ] || fail "没拿到 qrsig cookie"
echo "qrsig len=${#SIG}"

TOK=$(python3 - "$SIG" <<'PY'
import sys
e = 0
for c in sys.argv[1].encode():
    e = (e << 5) + e + c
    e &= 0xFFFFFFFF
print(e & 0x7FFFFFFF)
PY
) || fail "hash33 计算失败"
echo "ptqrtoken=$TOK"

TS=$(python3 -c 'import time;print(int(time.time()*1000))')
body=$(curl -sS -b jar.txt -A "$UA" -e 'https://xui.ptlogin2.qq.com/' \
  "https://ssl.ptlogin2.qq.com/ptqrlogin?u1=https%3A%2F%2Fgraph.qq.com%2Foauth2.0%2Flogin_jump&ptqrtoken=$TOK&ptredirect=0&h=1&t=1&g=1&from_ui=1&ptlang=2052&action=0-0-$TS&js_ver=20102616&js_type=1&pt_uistyle=40&aid=716027609&daid=383&pt_3rd_aid=100497308&has_onekey=1") || fail "ptqrlogin 请求失败"
echo "ptqrlogin: ${body:0:120}"
case "$body" in
  *"ptuiCB('66'"*) echo "OK 轮询正常（未扫码）" ;;
  *"ptuiCB"*)       echo "WARN 返回了非 66 的 ptuiCB（可能风控）" ;;
  *)                fail "ptqrlogin 响应不含 ptuiCB：$body" ;;
esac

r=$(curl -sS -X POST 'https://u.y.qq.com/cgi-bin/musicu.fcg' -H 'Content-Type: application/json' \
  -H "User-Agent: $UA" -H 'Referer: https://y.qq.com/' \
  --data '{"comm":{"ct":19,"cv":1859,"tmeLoginType":2},"req":{"module":"QQConnectLogin.LoginServer","method":"QQLogin","param":{"code":"smoke_test"}}}') || fail "QQLogin 请求失败"
echo "QQLogin: ${r:0:160}"
case "$r" in
  *'"req":{'*'QQConnectLogin'*|*'"req":{"code":'*) echo "OK QQLogin 模块可用" ;;
  *) fail "QQLogin 响应异常：$r" ;;
esac
echo "SMOKE PASS"
