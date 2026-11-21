package mc

import "runtime"

// archBits is the arch token Mojang uses in native classifiers: "32" or "64".
func archBits() string {
	if runtime.GOARCH == "386" || runtime.GOARCH == "arm" {
		return "32"
	}
	return "64"
}

// OSName is the platform name Mojang's rules use: "windows", "osx" or "linux".
func OSName() string {
	switch runtime.GOOS {
	case "windows":
		return "windows"
	case "darwin":
		return "osx"
	default:
		return "linux"
	}
}

// OSArch is the architecture name Mojang's rules use: "x86" or "x86_64".
func OSArch() string {
	if archBits() == "32" {
		return "x86"
	}
	return "x86_64"
}

// JavaExecutable is the Java binary's file name on the current platform.
func JavaExecutable() string {
	if OSName() == "windows" {
		return "java.exe"
	}
	return "java"
}

// JavawExecutable is the windowed launcher's file name. On Windows it starts
// Minecraft without attaching a console; elsewhere it is the same binary.
func JavawExecutable() string {
	if OSName() == "windows" {
		return "javaw.exe"
	}
	return "java"
}

// ClasspathSeparator is the separator the game's classpath uses here.
func ClasspathSeparator() string {
	if OSName() == "windows" {
		return ";"
	}
	return ":"
}
