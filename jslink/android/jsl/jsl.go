// Package jsl 是给 Android 用的 JSL 客户端封装，用 gomobile 编成 AAR。
//
// 构建：
//   gomobile bind -target=android/arm64,android/arm -androidapi 24 \
//       -o jsl.aar ./android/jsl
//
// Kotlin 侧只需要 Jsl.start(listen, udpListen, server, psk) / Jsl.stop()。
package jsl

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"io"
	"net"
	"sync"
	"time"
)

const (
	version = 1
	hsHello = 0x01
	hsAck   = 0x02

	tData = 0x10
	tFin  = 0x11

	infoHS  = "jsl/v1/hs"
	infoC2S = "jsl/v1/c2s"
	infoS2C = "jsl/v1/s2c"
	infoUDP = "jsl/v1/udp"

	tsWindow = 180
)

var magic = []byte("JSL1")
var zeroNonce = make([]byte, 12)

var (
	mu      sync.Mutex
	closing chan struct{}
	wg      sync.WaitGroup
)

// Version 返回协议版本，供 UI 显示。
func Version() string { return "JSL/1" }

// Running 报告隧道是否在跑。
func Running() bool {
	mu.Lock()
	defer mu.Unlock()
	return closing != nil
}

// Start 在本地起 TCP/UDP 入口，把流量经 JSL 隧道送到 server。
//   listen     本地 TCP 入口，例如 "127.0.0.1:15616"（xray 的 outbound 指到这里）
//   udpListen  本地 UDP 入口，例如 "127.0.0.1:15617"
//   server     服务器地址，例如 "103.236.96.124:39520"
//   pskHex     32 字节 hex 预共享密钥
func Start(listen, udpListen, server, pskHex string) error {
	mu.Lock()
	if closing != nil {
		mu.Unlock()
		return errors.New("already running")
	}
	psk, err := hex.DecodeString(pskHex)
	if err != nil || len(psk) < 16 {
		mu.Unlock()
		return errors.New("bad psk")
	}
	stop := make(chan struct{})
	closing = stop
	mu.Unlock()

	ln, err := net.Listen("tcp", listen)
	if err != nil {
		stopNow()
		return err
	}

	ul, uerr := net.ListenPacket("udp", udpListen)
	if uerr == nil {
		wg.Add(1)
		go udpLoop(ul, server, psk, stop)
	}

	wg.Add(1)
	go func() {
		defer wg.Done()
		for {
			c, aerr := ln.Accept()
			if aerr != nil {
				return
			}
			wg.Add(1)
			go func(conn net.Conn) {
				defer wg.Done()
				handleTCP(conn, server, psk, stop)
			}(c)
		}
	}()

	go func() {
		<-stop
		ln.Close()
		if ul != nil {
			ul.Close()
		}
	}()
	return nil
}

// Stop 关闭隧道。
func Stop() {
	mu.Lock()
	stop := closing
	closing = nil
	mu.Unlock()
	if stop != nil {
		close(stop)
	}
	wg.Wait()
}

func stopNow() {
	mu.Lock()
	closing = nil
	mu.Unlock()
}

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
	return e.Sum(nil)
}

func newAEAD(key []byte) cipher.AEAD {
	b, _ := aes.NewCipher(key)
	a, _ := cipher.NewGCM(b)
	return a
}

func sealPacket(psk, pt []byte, info string) ([]byte, error) {
	nonce := make([]byte, 12)
	if _, err := rand.Read(nonce); err != nil {
		return nil, err
	}
	ct := newAEAD(hkdf(psk, nonce, info)).Seal(nil, zeroNonce, pt, nil)
	out := make([]byte, 12+len(ct))
	copy(out, nonce)
	copy(out[12:], ct)
	return out, nil
}

func unsealPacket(psk, pkt []byte, info string) ([]byte, error) {
	if len(pkt) < 28 {
		return nil, errors.New("short")
	}
	return newAEAD(hkdf(psk, pkt[:12], info)).Open(nil, zeroNonce, pkt[12:], nil)
}

func buildHS(psk []byte, typ byte, nonce []byte) ([]byte, error) {
	pl := make([]byte, 0, 28)
	pl = append(pl, magic...)
	pl = append(pl, version, typ, 0, 0)
	var b8 [8]byte
	binary.BigEndian.PutUint64(b8[:], uint64(time.Now().Unix()))
	pl = append(pl, b8[:]...)
	pl = append(pl, nonce...)
	return sealPacket(psk, pl, infoHS)
}

func parseHS(psk, pkt []byte) (byte, []byte, error) {
	pl, err := unsealPacket(psk, pkt, infoHS)
	if err != nil {
		return 0, nil, err
	}
	if len(pl) != 28 || string(pl[:4]) != "JSL1" || pl[4] != version {
		return 0, nil, errors.New("bad hs")
	}
	ts := int64(binary.BigEndian.Uint64(pl[8:16]))
	if d := time.Now().Unix() - ts; d > tsWindow || d < -tsWindow {
		return 0, nil, errors.New("ts")
	}
	n := make([]byte, 12)
	copy(n, pl[16:28])
	return pl[5], n, nil
}

func writeRecord(c net.Conn, body []byte) error {
	h := make([]byte, 2)
	binary.BigEndian.PutUint16(h, uint16(len(body)))
	if _, err := c.Write(h); err != nil {
		return err
	}
	_, err := c.Write(body)
	return err
}

func readRecord(c net.Conn) ([]byte, error) {
	h := make([]byte, 2)
	if _, err := io.ReadFull(c, h); err != nil {
		return nil, err
	}
	n := int(binary.BigEndian.Uint16(h))
	if n == 0 {
		return nil, errors.New("bad len")
	}
	b := make([]byte, n)
	if _, err := io.ReadFull(c, b); err != nil {
		return nil, err
	}
	return b, nil
}

type session struct {
	c      net.Conn
	snd    cipher.AEAD
	rcv    cipher.AEAD
	sndSeq uint64
	rcvSeq uint64
}

func newSession(c net.Conn, psk, cnonce, snonce []byte, client bool) *session {
	var sk, rk []byte
	if client {
		sk = hkdf(psk, cnonce, infoC2S)
		rk = hkdf(psk, snonce, infoS2C)
	} else {
		sk = hkdf(psk, snonce, infoS2C)
		rk = hkdf(psk, cnonce, infoC2S)
	}
	return &session{c: c, snd: newAEAD(sk), rcv: newAEAD(rk)}
}

func (s *session) send(typ byte, payload []byte) error {
	s.sndSeq++
	n := make([]byte, 12)
	binary.BigEndian.PutUint64(n[4:], s.sndSeq)
	pl := make([]byte, 2+len(payload))
	pl[0] = typ
	copy(pl[2:], payload)
	return writeRecord(s.c, s.snd.Seal(nil, n, pl, nil))
}

func (s *session) recv() (byte, []byte, error) {
	ct, err := readRecord(s.c)
	if err != nil {
		return 0, nil, err
	}
	s.rcvSeq++
	n := make([]byte, 12)
	binary.BigEndian.PutUint64(n[4:], s.rcvSeq)
	pl, err := s.rcv.Open(nil, n, ct, nil)
	if err != nil {
		return 0, nil, err
	}
	if len(pl) < 2 {
		return 0, nil, errors.New("bad frame")
	}
	return pl[0], pl[2:], nil
}

// ---------------------------------------------------------------- client
func handleTCP(conn net.Conn, server string, psk []byte, stop chan struct{}) {
	defer conn.Close()
	up, err := net.DialTimeout("tcp", server, 10*time.Second)
	if err != nil {
		return
	}
	defer up.Close()

	cnonce := make([]byte, 12)
	rand.Read(cnonce)
	hello, err := buildHS(psk, hsHello, cnonce)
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
	typ, snonce, err := parseHS(psk, first)
	if err != nil || typ != hsAck {
		return
	}
	up.SetReadDeadline(time.Time{})
	sess := newSession(up, psk, cnonce, snonce, true)

	go func() {
		buf := make([]byte, 16384)
		for {
			n, rerr := conn.Read(buf)
			if n > 0 {
				if sess.send(tData, buf[:n]) != nil {
					return
				}
			}
			if rerr != nil {
				sess.send(tFin, nil)
				return
			}
		}
	}()

	for {
		select {
		case <-stop:
			return
		default:
		}
		t, p, rerr := sess.recv()
		if rerr != nil {
			return
		}
		if t == tData {
			if _, werr := conn.Write(p); werr != nil {
				return
			}
		} else if t == tFin {
			return
		}
	}
}

func udpLoop(ul net.PacketConn, server string, psk []byte, stop chan struct{}) {
	defer wg.Done()
	srv, err := net.Dial("udp", server)
	if err != nil {
		return
	}
	defer srv.Close()
	su := srv.(*net.UDPConn)

	var mu2 sync.Mutex
	flows := map[string]uint32{}
	rev := map[uint32]net.Addr{}
	var next uint32

	go func() {
		buf := make([]byte, 65535)
		for {
			n, rerr := su.Read(buf)
			if rerr != nil {
				return
			}
			pl, uerr := unsealPacket(psk, buf[:n], infoUDP)
			if uerr != nil || len(pl) < 16 {
				continue
			}
			flow := binary.BigEndian.Uint32(pl[4:8])
			mu2.Lock()
			dst := rev[flow]
			mu2.Unlock()
			if dst != nil {
				ul.WriteTo(pl[16:], dst)
			}
		}
	}()

	buf := make([]byte, 65535)
	for {
		n, src, rerr := ul.ReadFrom(buf)
		if rerr != nil {
			return
		}
		key := src.String()
		mu2.Lock()
		flow, ok := flows[key]
		if !ok {
			next++
			flow = next
			flows[key] = flow
			rev[flow] = src
		}
		mu2.Unlock()

		pl := make([]byte, 16+n)
		copy(pl, []byte("JSLU"))
		binary.BigEndian.PutUint32(pl[4:8], flow)
		copy(pl[16:], buf[:n])
		if pkt, e := sealPacket(psk, pl, infoUDP); e == nil {
			su.Write(pkt)
		}
	}
}
