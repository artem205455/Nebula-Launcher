package mc

import (
	"path/filepath"
	"strings"
	"testing"
)

func forgeProfile() *Version {
	return &Version{
		ID:           "1.8.9-forge",
		InheritsFrom: "1.8.9",
		MainClass:    "net.minecraft.launchwrapper.Launch",
		MinecraftArguments: "--username ${auth_player_name} --version ${version_name} " +
			"--gameDir ${game_directory} --assetsDir ${assets_root} --assetIndex ${assets_index_name} " +
			"--uuid ${auth_uuid} --accessToken ${access_token} --userProperties ${user_properties} " +
			"--userType ${user_type}",
		Assets: "1.8",
		Jar:    "1.8.9",
	}
}

func TestBuildLaunchAssemblesTheCommandLine(t *testing.T) {
	prepared := &Prepared{
		Version:    forgeProfile(),
		Classpath:  `/install/libraries/a.jar;/install/versions/1.8.9/1.8.9.jar`,
		AssetIndex: "1.8",
	}
	command, err := BuildLaunch(prepared, LaunchOptions{
		JavaPath:   `C:\Java\jre8\bin\javaw.exe`,
		GameDir:    `C:\Users\Some One\game`,
		InstallDir: `C:\Nebula\Client`,
		Username:   "Player",
		UUID:       "11111111-2222-3333-4444-555555555555",
		AccessToken: "0",
		UserType:   "legacy",
		MemoryMB:   3072,
		VersionName: "1.8.9-forge",
	})
	if err != nil {
		t.Fatalf("BuildLaunch: %v", err)
	}
	joined := strings.Join(command.Args, " ")
	// The asset folder is joined with the host separator, so the expectation is
	// built the same way rather than hard-coded with backslashes.
	assetsDir := filepath.Join(`C:\Nebula\Client`, "assets")

	for _, want := range []string{
		"-Xmx3072M",
		"-cp " + prepared.Classpath,
		"net.minecraft.launchwrapper.Launch",
		"--username Player",
		"--version 1.8.9-forge",
		`--gameDir C:\Users\Some One\game`,
		"--assetsDir " + assetsDir,
		"--assetIndex 1.8",
		"--userProperties {}",
		"--tweakClass net.minecraftforge.fml.common.launcher.FMLTweaker",
	} {
		if !strings.Contains(joined, want) {
			t.Fatalf("the command line is missing %q\n%s", want, joined)
		}
	}
	if command.Dir != `C:\Users\Some One\game` {
		t.Fatalf("the working directory must be the game directory, got %q", command.Dir)
	}
	// A template that already carries the tweak class must not get a second one.
	if strings.Count(joined, "--tweakClass") != 1 {
		t.Fatalf("expected exactly one --tweakClass, got %d", strings.Count(joined, "--tweakClass"))
	}
}

func TestBuildLaunchAddsTheTweakClassWhenTheTemplateHasNone(t *testing.T) {
	profile := forgeProfile()
	profile.MinecraftArguments = "--username ${auth_player_name} --gameDir ${game_directory}"
	prepared := &Prepared{Version: profile, Classpath: "a.jar", AssetIndex: "1.8"}

	command, err := BuildLaunch(prepared, LaunchOptions{JavaPath: "java", InstallDir: "/i", GameDir: "/g"})
	if err != nil {
		t.Fatalf("BuildLaunch: %v", err)
	}
	joined := strings.Join(command.Args, " ")
	if !strings.Contains(joined, "--tweakClass "+"net.minecraftforge.fml.common.launcher.FMLTweaker") {
		t.Fatalf("launchwrapper without a tweak class would start vanilla Minecraft:\n%s", joined)
	}
}

func TestBuildLaunchRejectsIncompleteInput(t *testing.T) {
	if _, err := BuildLaunch(nil, LaunchOptions{JavaPath: "java"}); err == nil {
		t.Fatal("no prepared version must be refused")
	}
	prepared := &Prepared{Version: forgeProfile(), Classpath: "a.jar"}
	if _, err := BuildLaunch(prepared, LaunchOptions{InstallDir: "/i"}); err == nil {
		t.Fatal("no java executable must be refused")
	}
	if _, err := BuildLaunch(prepared, LaunchOptions{JavaPath: "java"}); err == nil {
		t.Fatal("no install folder must be refused")
	}
}

func TestBuildLaunchFallsBackToTheDefaultTemplate(t *testing.T) {
	profile := forgeProfile()
	profile.MinecraftArguments = ""
	prepared := &Prepared{Version: profile, Classpath: "a.jar", AssetIndex: "1.8"}
	command, err := BuildLaunch(prepared, LaunchOptions{
		JavaPath:   "java",
		InstallDir: "/i",
		GameDir:    "/g",
		Username:   "Alex",
	})
	if err != nil {
		t.Fatalf("BuildLaunch: %v", err)
	}
	joined := strings.Join(command.Args, " ")
	for _, want := range []string{
		"--username Alex",
		"--gameDir /g",
		"--assetsDir " + filepath.Join("/i", "assets"),
	} {
		if !strings.Contains(joined, want) {
			t.Fatalf("the fallback template is missing %q\n%s", want, joined)
		}
	}
}

func TestClasspathSeparatorMatchesThePlatform(t *testing.T) {
	separator := ClasspathSeparator()
	if separator != ";" && separator != ":" {
		t.Fatalf("unexpected classpath separator %q", separator)
	}
}
