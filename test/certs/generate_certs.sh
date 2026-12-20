#!/bin/bash

# 生成测试用的mTLS证书

echo "Generating mTLS test certificates..."

# 生成CA私钥
openssl genrsa -out ca.key 2048

# 生成CA证书
openssl req -new -x509 -days 365 -key ca.key -out ca.crt -subj "/C=CN/ST=State/L=City/O=Organization/CN=Test CA"

# 生成服务器私钥
openssl genrsa -out server.key 2048

# 生成服务器证书请求
openssl req -new -key server.key -out server.csr -subj "/C=CN/ST=State/L=City/O=Organization/CN=localhost"

# 使用CA签名服务器证书
openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial -out server.crt -days 365

# 生成第二张服务器证书（SNI 测试用，CN=second.example）
openssl genrsa -out server2.key 2048
openssl req -new -key server2.key -out server2.csr -subj "/C=CN/ST=State/L=City/O=Organization/CN=second.example"
openssl x509 -req -in server2.csr -CA ca.crt -CAkey ca.key -CAcreateserial -out server2.crt -days 365

# 生成客户端私钥
openssl genrsa -out client.key 2048

# 生成客户端证书请求
openssl req -new -key client.key -out client.csr -subj "/C=CN/ST=State/L=City/O=Organization/CN=Test Client"

# 使用CA签名客户端证书
openssl x509 -req -in client.csr -CA ca.crt -CAkey ca.key -CAcreateserial -out client.crt -days 365

# 生成吊销了客户端证书的 CRL（CRL 校验测试用）
CRL_DIR=$(mktemp -d)
mkdir -p "$CRL_DIR/newcerts"
touch "$CRL_DIR/index.txt"
echo 1000 > "$CRL_DIR/serial"
echo 1000 > "$CRL_DIR/crlnumber"
CERT_DIR=$(pwd)
cat > "$CRL_DIR/ca.cnf" <<EOF
[ca]
default_ca = CA_default
[CA_default]
dir = $CRL_DIR
database = $CRL_DIR/index.txt
new_certs_dir = $CRL_DIR/newcerts
certificate = $CERT_DIR/ca.crt
private_key = $CERT_DIR/ca.key
serial = $CRL_DIR/serial
crlnumber = $CRL_DIR/crlnumber
default_md = sha256
default_crl_days = 3650
policy = policy_any
[policy_any]
commonName = optional
EOF
openssl ca -config "$CRL_DIR/ca.cnf" -revoke client.crt
openssl ca -config "$CRL_DIR/ca.cnf" -gencrl -out ca.crl
rm -rf "$CRL_DIR"

# 清理临时文件
rm server.csr server2.csr client.csr ca.srl

echo "Certificates generated successfully!"
echo "Files created:"
echo "  ca.crt, ca.key - CA certificate and private key"
echo "  server.crt, server.key - Server certificate and private key"
echo "  client.crt, client.key - Client certificate and private key"
echo "  ca.crl - CRL revoking client.crt (CRL checking tests)"
echo ""
echo "Test with:"
echo "  curl --cert client.crt --key client.key --cacert ca.crt https://localhost:8443/"