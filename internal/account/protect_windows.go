//go:build windows

package account

// The vault is encrypted with Windows DPAPI, scoped to the current user: only
// the same Windows account on the same machine can decrypt it, and the file is
// ciphertext, so no refresh token is readable in a JSON file, in a backup, or by
// another program on the machine.

import (
	"errors"
	"fmt"
	"runtime"
	"syscall"
	"unsafe"
)

// cryptProtectUIForbidden keeps DPAPI from showing a prompt: the launcher runs
// in a window of its own, and a hidden prompt would block it.
const cryptProtectUIForbidden = 0x1

var (
	crypt32          = syscall.NewLazyDLL("crypt32.dll")
	kernel32         = syscall.NewLazyDLL("kernel32.dll")
	procProtect      = crypt32.NewProc("CryptProtectData")
	procUnprotect    = crypt32.NewProc("CryptUnprotectData")
	procLocalFree    = kernel32.NewProc("LocalFree")
)

type dataBlob struct {
	size uint32
	data *byte
}

// DefaultProtector is Windows DPAPI.
func DefaultProtector() Protector {
	return Protector{Protect: protectData, Unprotect: unprotectData}
}

func protectData(plain []byte) ([]byte, error) {
	if len(plain) == 0 {
		return nil, errors.New("nothing to protect")
	}
	in := dataBlob{size: uint32(len(plain)), data: &plain[0]}
	var out dataBlob
	ret, _, callErr := procProtect.Call(
		uintptr(unsafe.Pointer(&in)),
		0, // description
		0, // entropy
		0, // reserved
		0, // prompt struct
		uintptr(cryptProtectUIForbidden),
		uintptr(unsafe.Pointer(&out)),
	)
	runtime.KeepAlive(plain)
	if ret == 0 {
		return nil, fmt.Errorf("CryptProtectData: %v", callErr)
	}
	return takeBlob(&out)
}

func unprotectData(protected []byte) ([]byte, error) {
	if len(protected) == 0 {
		return nil, errors.New("nothing to unprotect")
	}
	in := dataBlob{size: uint32(len(protected)), data: &protected[0]}
	var out dataBlob
	ret, _, callErr := procUnprotect.Call(
		uintptr(unsafe.Pointer(&in)),
		0, // description
		0, // entropy
		0, // reserved
		0, // prompt struct
		uintptr(cryptProtectUIForbidden),
		uintptr(unsafe.Pointer(&out)),
	)
	runtime.KeepAlive(protected)
	if ret == 0 {
		return nil, fmt.Errorf("CryptUnprotectData: %v", callErr)
	}
	return takeBlob(&out)
}

// takeBlob copies the bytes DPAPI allocated and frees them with LocalFree.
func takeBlob(blob *dataBlob) ([]byte, error) {
	if blob.data == nil || blob.size == 0 {
		return nil, errors.New("DPAPI returned nothing")
	}
	out := make([]byte, blob.size)
	copy(out, unsafe.Slice(blob.data, blob.size))
	procLocalFree.Call(uintptr(unsafe.Pointer(blob.data)))
	return out, nil
}
