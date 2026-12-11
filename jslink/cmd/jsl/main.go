// JSL v1 —— 服务端 / 客户端（纯标准库，无外部依赖）
//
// 构建：
//   go build -trimpath -ldflags "-s -w" -o jsl.exe ./cmd/jsl
//   GOOS=linux   go build -o jsl-linux  ./cmd/jsl
//   GOOS=android GOARCH=arm64 go build -buildmode=c-shared -o libjsl.so ./cmd/jsl  (或用 android/ 里的 gomobile 包)
//
// 用法：
//   jsl server --listen 0.0.0.0:5616 --upstream 127.0.0.1:5617 --udp-upstream 127.0.0.1:5620 --psk <hex> [--lure 127.0.0.1:8080]
//   jsl client --listen 127.0.0.1:15616 --udp-listen 127.0.0.1:15617 --server 103.236.96.124:39520 --psk <hex>
//   jsl genpsk
package main

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"os"
	"sync"
	"time"
)

// ---------------------------------------------------------------- 常量
const (
	version = 1
	hsHello = 0x01
	hsAck   = 0x02

	tData = 0x10
	tFin  = 0x11
	tPing = 0x12
	tPong = 0x13

	infoHS  = "jsl/v1/hs"
	infoC2S = "jsl/v1/c2s"
	infoS2C = "jsl/v1/s2c"
	infoUDP = "jsl/v1/udp"

	tsWindow = 180
	maxRec   = 1 << 16
)

var magic = []byte("JSL1")
var zeroNonce = make([]byte, 12)

// ---------------------------------------------------------------- crypto
func hkdf(secret, salt []byte, info string) []byte {
	if len(salt) == 0 {
		salt = make([]byte, sha256.Size)
	}
	m := hmac.New(sha256.New, salt)
	m.Write(secret)
	prk := m.Sum(nil)
	e := hmac.New(sha256.New, prk)
	e.Write([]byte(info))
	e.Write([]byte{0x01})
	return e.Sum(nil) // 32 字节
}

func newAEAD(key []byte) (cipher.AEAD, error) {
	b, err := aes.NewCipher(key)
	if err != nil {
		return nil, err
	}
	return cipher.NewGCM(b)
}

// sealPacket: nonce(12) || AES-256-GCM(plaintext)，密钥用 nonce 当 HKDF salt
func sealPacket(psk, plaintext []byte, info string) ([]byte, error) {
	nonce := make([]byte, 12)
	if _, err := rand.Read(nonce); err != nil {
		return nil, err
	}
	a, err := newAEAD(hkdf(psk, nonce, info))
	if err != nil {
		return nil, err
	}
	ct := a.Seal(nil, zeroNonce, plaintext, nil)
	out := make([]byte, 12+len(ct))
	copy(out, nonce)
	copy(out[12:], ct)
	return out, nil
}

func unsealPacket(psk, packet []byte, info string) ([]byte, error) {
	if len(packet) < 28 {
		return nil, errors.New("short packet")
	}
	a, err := newAEAD(hkdf(psk, packet[:12], info))
	if err != nil {
		return nil, err
	}
	return a.Open(nil, zeroNonce, packet[12:], nil)
}

func buildHS(psk []byte, typ byte, nonce []byte, pad int) ([]byte, error) {
	pl := make([]byte, 0, 28+pad)
	pl = append(pl, magic...)
	pl = append(pl, version, typ)
	var b2 [2]byte
	binary.BigEndian.PutUint16(b2[:], uint16(pad))
	pl = append(pl, b2[:]...)
	var b8 [8]byte
	binary.BigEndian.PutUint64(b8[:], uint64(time.Now().Unix()))
	pl = append(pl, b8[:]...)
	pl = append(pl, nonce...)
	if pad > 0 {
		p := make([]byte, pad)
		rand.Read(p)
		pl = append(pl, p...)
	}
	return sealPacket(psk, pl, infoHS)
}

func parseHS(psk, packet []byte) (byte, []byte, error) {
	pl, err := unsealPacket(psk, packet, infoHS)
	if err != nil {
		return 0, nil, err
	}
	if len(pl) < 28 || string(pl[:4]) != "JSL1" || pl[4] != version {
		return 0, nil, errors.New("bad handshake")
	}
	typ := pl[5]
	pad := int(binary.BigEndian.Uint16(pl[6:8]))
	ts := int64(binary.BigEndian.Uint64(pl[8:16]))
	if len(pl) != 28+pad {
		return 0, nil, errors.New("bad padding")
	}
	if d := time.Now().Unix() - ts; d > tsWindow || d < -tsWindow {
		return 0, nil, errors.New("ts out of window")
	}
	nonce := make([]byte, 12)
	copy(nonce, pl[16:28])
	return typ, nonce, nil
}

// ---------------------------------------------------------------- 记录层
func writeRecord(c net.Conn, body []byte) error {
	hdr := make([]byte, 2)
	binary.BigEndian.PutUint16(hdr, uint16(len(body)))
	if _, err := c.Write(hdr); err != nil {
		return err
	}
	_, err := c.Write(body)
	return err
}

func readRecord(c net.Conn) ([]byte, error) {
	hdr := make([]byte, 2)
	if _, err := io.ReadFull(c, hdr); err != nil {
		return nil, err
	}
	n := int(binary.BigEndian.Uint16(hdr))
	if n == 0 || n > maxRec {
		return nil, errors.New("bad record len")
	}
	body := make([]byte, n)
	if _, err := io.ReadFull(c, body); err != nil {
		return nil, err
	}
	return body, nil
}

type session struct {
	c      net.Conn
	snd    cipher.AEAD
	rcv    cipher.AEAD
	sndSeq uint64
	rcvSeq uint64
	padMax int
}

func newSession(c net.Conn, psk, cnonce, snonce []byte, isClient bool, padMax int) (*session, error) {
	var sk, rk []byte
	if isClient {
		sk = hkdf(psk, cnonce, infoC2S)
		rk = hkdf(psk, snonce, infoS2C)
	} else {
		sk = hkdf(psk, snonce, infoS2C)
		rk = hkdf(psk, cnonce, infoC2S)
	}
	sa, err := newAEAD(sk)
	if err != nil {
		return nil, err
	}
	ra, err := newAEAD(rk)
	if err != nil {
		return nil, err
	}
	return &session{c: c, snd: sa, rcv: ra, padMax: padMax}, nil
}

func (s *session) sendFrame(typ byte, payload []byte) error {
	pad := 0
	if s.padMax > 0 {
		var b [1]byte
		rand.Read(b[:])
		pad = int(b[0]) % (s.padMax + 1)
	}
	pl := make([]byte, 2+pad+len(payload))
	pl[0] = typ
	pl[1] = byte(pad)
	if pad > 0 {
		rand.Read(pl[2 : 2+pad])
	}
	copy(pl[2+pad:], payload)

	s.sndSeq++
	nonce := make([]byte, 12)
	binary.BigEndian.PutUint64(nonce[4:], s.sndSeq)
	ct := s.snd.Seal(nil, nonce, pl, nil)
	return writeRecord(s.c, ct)
}

func (s *session) recvFrame() (byte, []byte, error) {
	ct, err := readRecord(s.c)
	if err != nil {
		return 0, nil, err
	}
	s.rcvSeq++
	nonce := make([]byte, 12)
	binary.BigEndian.PutUint64(nonce[4:], s.rcvSeq)
	pl, err := s.rcv.Open(nil, nonce, ct, nil)
	if err != nil {
		return 0, nil, err
	}
	if len(pl) < 2 {
		return 0, nil, errors.New("bad frame")
	}
	pad := int(pl[1])
	if 2+pad > len(pl) {
		return 0, nil, errors.New("bad frame pad")
	}
	return pl[0], pl[2+pad:], nil
}

// ---------------------------------------------------------------- 泵
func rawToFrames(src net.Conn, s *session) {
	buf := make([]byte, 16384)
	for {
		n, err := src.Read(buf)
		if n > 0 {
			if e := s.sendFrame(tData, buf[:n]); e != nil {
				break
			}
		}
		if err != nil {
			s.sendFrame(tFin, nil)
			return
		}
	}
}

func framesToRaw(s *session, dst net.Conn) {
	for {
		typ, p, err := s.recvFrame()
		if err != nil {
			return
		}
		switch typ {
		case tData:
			if _, err := dst.Write(p); err != nil {
				return
			}
		case tFin:
			if c, ok := dst.(*net.TCPConn); ok {
				c.CloseWrite()
			}
			return
		case tPing:
			s.sendFrame(tPong, nil)
		}
	}
}

func splice(a, b net.Conn) {
	done := make(chan struct{}, 1)
	go func() {
		io.Copy(b, a)
		if c, ok := b.(*net.TCPConn); ok {
			c.CloseWrite()
		}
		done <- struct{}{}
	}()
	io.Copy(a, b)
	if c, ok := a.(*net.TCPConn); ok {
		c.CloseWrite()
	}
	<-done
}

// ---------------------------------------------------------------- server
type server struct {
	psk        []byte
	upstream   string
	udpUp      string
	lure       string
	padMax     int
	flows      map[string]*net.UDPConn
	flowsLock  sync.Mutex
	udpSock    *net.UDPConn
	udpSockErr error
}

func (s *server) handleTCP(conn net.Conn) {
	defer conn.Close()
	conn.SetReadDeadline(time.Now().Add(3 * time.Second))
	first, err := readRecord(conn)
	if err != nil {
		s.onProbe(conn, err)
		return
	}
	typ, cnonce, err := parseHS(s.psk, first)
	if err != nil || typ != hsHello {
		s.onProbe(conn, err)
		return
	}
	conn.SetReadDeadline(time.Time{})

	snonce := make([]byte, 12)
	rand.Read(snonce)
	ack, err := buildHS(s.psk, hsAck, snonce, 0)
	if err != nil {
		return
	}
	if err := writeRecord(conn, ack); err != nil {
		return
	}
	sess, err := newSession(conn, s.psk, cnonce, snonce, false, s.padMax)
	if err != nil {
		return
	}
	up, err := net.DialTimeout("tcp", s.upstream, 10*time.Second)
	if err != nil {
		return
	}
	defer up.Close()
	log.Printf("[+] tunnel %s -> %s", conn.RemoteAddr(), s.upstream)
	go framesToRaw(sess, up)
	rawToFrames(up, sess)
}

func (s *server) onProbe(conn net.Conn, cause error) {
	if s.lure != "" {
		if lure, err := net.DialTimeout("tcp", s.lure, 5*time.Second); err == nil {
			log.Printf("[~] probe %s -> lure %s", conn.RemoteAddr(), s.lure)
			conn.SetReadDeadline(time.Time{})
			splice(conn, lure)
			lure.Close()
			return
		}
	}
	var b [1]byte
	rand.Read(b[:])
	time.Sleep(time.Duration(150+int(b[0])) * time.Millisecond)
	log.Printf("[~] probe %s dropped", conn.RemoteAddr())
}

func (s *server) udpRun(addr string) {
	pc, err := net.ListenUDP("udp", mustUDP(addr))
	if err != nil {
		log.Printf("[!] udp listen %s: %v", addr, err)
		return
	}
	s.udpSock = pc
	log.Printf("[*] JSL udp on %s -> %s", addr, s.udpUp)
	buf := make([]byte, 65535)
	for {
		n, cli, err := pc.ReadFromUDP(buf)
		if err != nil {
			return
		}
		pl, err := unsealPacket(s.psk, buf[:n], infoUDP)
		if err != nil || len(pl) < 16 || string(pl[:4]) != "JSLU" {
			continue
		}
		flow := binary.BigEndian.Uint32(pl[4:8])
		payload := pl[16:]
		key := fmt.Sprintf("%d|%s", flow, cli.String())

		s.flowsLock.Lock()
		up, ok := s.flows[key]
		if !ok {
			u, derr := net.Dial("udp", s.udpUp)
			if derr == nil {
				up = u.(*net.UDPConn)
				s.flows[key] = up
				go s.udpReply(up, cli, flow, key)
			}
		}
		s.flowsLock.Unlock()
		if up != nil {
			up.Write(payload)
		}
	}
}

func (s *server) udpReply(up *net.UDPConn, cli *net.UDPAddr, flow uint32, key string) {
	buf := make([]byte, 65535)
	for {
		n, err := up.Read(buf)
		if err != nil {
			break
		}
		pl := make([]byte, 16+n)
		copy(pl, []byte("JSLU"))
		binary.BigEndian.PutUint32(pl[4:8], flow)
		copy(pl[16:], buf[:n])
		if pkt, err := sealPacket(s.psk, pl, infoUDP); err == nil {
			s.udpSock.WriteToUDP(pkt, cli)
		}
	}
	s.flowsLock.Lock()
	delete(s.flows, key)
	s.flowsLock.Unlock()
}

// ---------------------------------------------------------------- client
type client struct {
	psk     []byte
	server  string
	padMax  int
	flows   map[string]uint32
	flowMu  sync.Mutex
	reverse map[uint32]*net.UDPAddr
	nextID  uint32
	udpSock *net.UDPConn
}

func (c *client) handleTCP(conn net.Conn) {
	defer conn.Close()
	up, err := net.DialTimeout("tcp", c.server, 10*time.Second)
	if err != nil {
		log.Printf("[!] dial %s: %v", c.server, err)
		return
	}
	defer up.Close()

	cnonce := make([]byte, 12)
	rand.Read(cnonce)
	hello, err := buildHS(c.psk, hsHello, cnonce, 0)
	if err != nil {
		return
	}
	if err := writeRecord(up, hello); err != nil {
		return
	}
	up.SetReadDeadline(time.Now().Add(8 * time.Second))
	first, err := readRecord(up)
	if err != nil {
		return
	}
	typ, snonce, err := parseHS(c.psk, first)
	if err != nil || typ != hsAck {
		log.Printf("[!] bad ack")
		return
	}
	up.SetReadDeadline(time.Time{})

	sess, err := newSession(up, c.psk, cnonce, snonce, true, c.padMax)
	if err != nil {
		return
	}
	log.Printf("[+] local %s -> %s", conn.RemoteAddr(), c.server)
	go rawToFrames(conn, sess)
	framesToRaw(sess, conn)
}

func (c *client) udpRun(listen, server string) {
	local, err := net.ListenUDP("udp", mustUDP(listen))
	if err != nil {
		log.Printf("[!] udp listen %s: %v", listen, err)
		return
	}
	srv, err := net.Dial("udp", server)
	if err != nil {
		log.Printf("[!] udp dial %s: %v", server, err)
		return
	}
	su := srv.(*net.UDPConn)
	log.Printf("[*] JSL udp %s -> %s", listen, server)

	go func() {
		buf := make([]byte, 65535)
		for {
			n, err := su.Read(buf)
			if err != nil {
				return
			}
			pl, err := unsealPacket(c.psk, buf[:n], infoUDP)
			if err != nil || len(pl) < 16 {
				continue
			}
			flow := binary.BigEndian.Uint32(pl[4:8])
			c.flowMu.Lock()
			dst := c.reverse[flow]
			c.flowMu.Unlock()
			if dst != nil {
				local.WriteToUDP(pl[16:], dst)
			}
		}
	}()

	buf := make([]byte, 65535)
	for {
		n, src, err := local.ReadFromUDP(buf)
		if err != nil {
			return
		}
		key := src.String()
		c.flowMu.Lock()
		flow, ok := c.flows[key]
		if !ok {
			c.nextID++
			flow = c.nextID
			c.flows[key] = flow
			c.reverse[flow] = src
		}
		c.flowMu.Unlock()

		pl := make([]byte, 16+n)
		copy(pl, []byte("JSLU"))
		binary.BigEndian.PutUint32(pl[4:8], flow)
		copy(pl[16:], buf[:n])
		if pkt, err := sealPacket(c.psk, pl, infoUDP); err == nil {
			su.Write(pkt)
		}
	}
}

// ---------------------------------------------------------------- main
func mustUDP(s string) *net.UDPAddr {
	a, err := net.ResolveUDPAddr("udp", s)
	if err != nil {
		log.Fatalf("bad addr %s: %v", s, err)
	}
	return a
}

func parsePSK(s string) []byte {
	b, err := hex.DecodeString(s)
	if err != nil || len(b) < 16 {
		log.Fatalf("bad psk (need hex, >=16 bytes)")
	}
	return b
}

func main() {
	log.SetFlags(log.Ltime)
	if len(os.Args) < 2 {
		fmt.Println("usage: jsl server|client|genpsk ...")
		os.Exit(2)
	}
	switch os.Args[1] {
	case "genpsk":
		k := make([]byte, 32)
		rand.Read(k)
		fmt.Println(hex.EncodeToString(k))

	case "server":
		fs := flag.NewFlagSet("server", flag.ExitOnError)
		listen := fs.String("listen", "0.0.0.0:5616", "监听地址（TCP+UDP 同端口）")
		up := fs.String("upstream", "127.0.0.1:5617", "Xray VLESS TCP inbound")
		upUDP := fs.String("udp-upstream", "127.0.0.1:5620", "Xray mKCP inbound")
		lure := fs.String("lure", "", "未识别流量转发到的诱饵站点 host:port")
		pad := fs.Int("pad-max", 0, "每帧随机填充上限（字节）")
		psk := fs.String("psk", "", "预共享密钥 hex")
		fs.Parse(os.Args[2:])

		s := &server{psk: parsePSK(*psk), upstream: *up, udpUp: *upUDP, lure: *lure,
			padMax: *pad, flows: map[string]*net.UDPConn{}}
		go s.udpRun(*listen)

		ln, err := net.Listen("tcp", *listen)
		if err != nil {
			log.Fatalf("listen: %v", err)
		}
		log.Printf("[*] JSL server on %s  tcp->%s  udp->%s", *listen, *up, *upUDP)
		for {
			c, err := ln.Accept()
			if err != nil {
				continue
			}
			go s.handleTCP(c)
		}

	case "client":
		fs := flag.NewFlagSet("client", flag.ExitOnError)
		listen := fs.String("listen", "127.0.0.1:15616", "本地 TCP 入口（给 xray 用）")
		udpListen := fs.String("udp-listen", "127.0.0.1:15617", "本地 UDP 入口")
		server := fs.String("server", "103.236.96.124:39520", "服务器地址")
		pad := fs.Int("pad-max", 0, "每帧随机填充上限（字节）")
		psk := fs.String("psk", "", "预共享密钥 hex")
		fs.Parse(os.Args[2:])

		c := &client{psk: parsePSK(*psk), server: *server, padMax: *pad,
			flows: map[string]uint32{}, reverse: map[uint32]*net.UDPAddr{}}
		go c.udpRun(*udpListen, *server)

		ln, err := net.Listen("tcp", *listen)
		if err != nil {
			log.Fatalf("listen: %v", err)
		}
		log.Printf("[*] JSL client on %s -> %s", *listen, *server)
		for {
			cc, err := ln.Accept()
			if err != nil {
				continue
			}
			go c.handleTCP(cc)
		}

	default:
		fmt.Println("usage: jsl server|client|genpsk ...")
		os.Exit(2)
	}
}
