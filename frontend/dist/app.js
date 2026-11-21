/* Nebula Launcher UI.
 *
 * One screen, two columns: what is installed and whether it is intact on the
 * left, what the launcher may change on the right. Everything the window shows
 * comes from the Go side (window.go.main.App.*) and from its events:
 *
 *   launcher:state     the whole State object, after anything changed
 *   launcher:progress  one progress snapshot
 *   launcher:error     a run failed, with a code the UI can explain
 *   launcher:exit      Minecraft exited
 *   launcher:update    an update was applied
 *
 * The progress bar only ever shows what the backend reported. There is no timer
 * animating it: a launch that has not moved really has not moved.
 */
(() => {
  "use strict";

  /* ---------- strings ---------- */

  const I18N = {
    ru: {
      play: "Играть",
      stop: "Остановить",
      cancelling: "Отмена…",
      update: "Обновить",
      recheck: "проверить",
      browse: "Обзор",
      dismiss: "скрыть",
      startAnyway: "всё равно запустить",
      installation: "Установка",
      integrity: "Целостность",
      java: "Java",
      gameDir: "Игровая папка",
      settings: "Настройки",
      username: "Имя игрока",
      memory: "Память",
      openInstall: "Папка установки",
      openGame: "Папка игры",
      logs: "Логи",
      notInstalled: "не установлено",
      integrity: {
        ok: "файлы совпадают",
        mismatch: "файлы отличаются",
        unchecked: "не проверялось",
        "missing-manifest": "нет списка контрольных сумм",
        "not-installed": "не установлено",
        error: "проверка не удалась",
      },
      errors: {
        "not-installed": "Nebula Client не установлен в этой папке. Запустите установщик Nebula.",
        "client-missing": "В установке нет NebulaClient jar. Запустите установщик Nebula для восстановления.",
        integrity: "Файлы клиента изменились. Установщик восстановит их, либо запустите игру всё равно.",
        java: "Не удалось подготовить Java 8. Проверьте подключение к интернету.",
        prepare: "Не удалось подготовить файлы Minecraft. Проверьте подключение и свободное место.",
        launch: "Minecraft не запустился.",
        update: "Обновление не удалось.",
        cancelled: "Запуск отменён.",
        install: "Запись об установке повреждена. Запустите установщик Nebula.",
      },
      running: "Minecraft запущен",
      exited: "Minecraft закрыт",
      upToDate: "Обновлений нет",
      customDir: "Игровая папка отличается от папки установки: клиент будет скопирован в mods/.",
      defaultDir: "По умолчанию используется папка установки.",
    },
    en: {
      play: "Play",
      stop: "Stop",
      cancelling: "Cancelling…",
      update: "Update",
      recheck: "check",
      browse: "Browse",
      dismiss: "dismiss",
      startAnyway: "start anyway",
      installation: "Installation",
      integrity: "Integrity",
      java: "Java",
      gameDir: "Game folder",
      settings: "Settings",
      username: "Player name",
      memory: "Memory",
      openInstall: "Install folder",
      openGame: "Game folder",
      logs: "Logs",
      notInstalled: "not installed",
      integrity: {
        ok: "files match",
        mismatch: "files differ",
        unchecked: "not checked",
        "missing-manifest": "no checksum manifest",
        "not-installed": "not installed",
        error: "the check failed",
      },
      errors: {
        "not-installed": "Nebula Client is not installed in this folder. Run the Nebula installer.",
        "client-missing": "The installation has no NebulaClient jar. Run the Nebula installer to repair it.",
        integrity: "The client files changed. The installer can repair them, or start the game anyway.",
        java: "A Java 8 runtime could not be prepared. Check the connection.",
        prepare: "Minecraft files could not be prepared. Check the connection and free space.",
        launch: "Minecraft did not start.",
        update: "The update failed.",
        cancelled: "The launch was cancelled.",
        install: "The installation record is damaged. Run the Nebula installer.",
      },
      running: "Minecraft is running",
      exited: "Minecraft closed",
      upToDate: "No updates",
      customDir: "The game folder differs from the install folder: the client will be copied into mods/.",
      defaultDir: "The install folder is used by default.",
    },
  };

  const lang = (navigator.language || "ru").toLowerCase().startsWith("en") ? "en" : "ru";
  const T = I18N[lang];

  /* ---------- bridge ---------- */

  let bridge = null;
  let eventsApi = null;
  let isMock = false;

  const MOCK_ALLOWED =
    location.protocol === "file:" || new URLSearchParams(location.search).has("mock");

  async function waitForBridge(timeoutMs) {
    const deadline = Date.now() + timeoutMs;
    for (;;) {
      if (window.go && window.go.main && window.go.main.App) {
        bridge = window.go.main.App;
        eventsApi = window.runtime || null;
        return true;
      }
      if (Date.now() >= deadline) return false;
      await new Promise((resolve) => setTimeout(resolve, 50));
    }
  }

  async function call(method, ...args) {
    if (bridge) return bridge[method](...args);
    if (isMock) return mockCall(method, ...args);
    throw new Error("launcher backend is not available");
  }

  /* ---------- dom ---------- */

  const $ = (selector) => document.querySelector(selector);
  const el = {
    body: document.body,
    launcherVersion: $("#launcher-version"),
    clientLine: $("#client-line"),
    clientVersion: $("#client-version"),
    clientSub: $("#client-sub"),
    integrity: $("#integrity"),
    integrityDetail: $("#integrity-detail"),
    recheck: $("#recheck"),
    java: $("#java"),
    javaSub: $("#java-sub"),
    gameDir: $("#game-dir"),
    gameDirInput: $("#game-dir-input"),
    gameHint: $("#game-hint"),
    username: $("#username"),
    memory: $("#memory"),
    browse: $("#browse"),
    update: $("#update"),
    play: $("#play"),
    progress: $("#progress"),
    bar: $("#bar"),
    percent: $("#percent"),
    stage: $("#stage"),
    updateNote: $("#update-note"),
    banner: $("#banner"),
    bannerText: $("#banner-text"),
    bannerAction: $("#banner-action"),
    bannerClose: $("#banner-close"),
    openInstall: $("#open-install"),
    openGame: $("#open-game"),
    openLogs: $("#open-logs"),
    minimise: $("#btn-min"),
    close: $("#btn-close"),
  };

  const state = { view: null, percent: 0, errorCode: "" };

  /* ---------- rendering ---------- */

  function applyI18n() {
    document.querySelectorAll("[data-i18n]").forEach((node) => {
      const key = node.getAttribute("data-i18n");
      if (typeof T[key] === "string") node.textContent = T[key];
    });
    document.documentElement.lang = lang;
  }

  function setSub(node, text, tone) {
    node.textContent = text || "";
    node.classList.remove("warn", "ok");
    if (tone) node.classList.add(tone);
  }

  function render(view) {
    if (!view) return;
    state.view = view;

    el.launcherVersion.textContent = view.launcherVersion || "";
    el.clientLine.textContent =
      "Minecraft 1.8.9 · Forge 11.15.1.2318 · " + (view.launcherVersion ? "Nebula " + view.launcherVersion : "");

    // Installation
    if (view.installed) {
      el.clientVersion.textContent = "Nebula Client " + (view.clientVersion || "?");
      const parts = [view.channel || "", view.installedAt ? "установлено " + view.installedAt : ""];
      setSub(el.clientSub, parts.filter(Boolean).join(" · "), "ok");
    } else {
      el.clientVersion.textContent = T.notInstalled;
      setSub(el.clientSub, view.installDir || "", "warn");
    }
    el.clientSub.title = view.installDir || "";

    // Integrity
    const status = view.integrity || "unchecked";
    el.integrity.textContent = T.integrity[status] || status;
    setSub(
      el.integrityDetail,
      view.integrityDetail || "",
      status === "ok" ? "ok" : status === "mismatch" || status === "error" ? "warn" : ""
    );

    // Java
    if (view.java) {
      el.java.textContent = "Java " + (view.javaVersion || "");
      setSub(el.javaSub, view.java, "ok");
    } else {
      el.java.textContent = lang === "en" ? "not found" : "не найдено";
      setSub(el.javaSub, view.javaProblem || "", "warn");
    }

    // Game folder
    el.gameDir.textContent = view.gameDir || "";
    if (document.activeElement !== el.gameDirInput) {
      el.gameDirInput.value = view.gameDir || "";
    }
    el.gameHint.textContent = view.customGameDir ? T.customDir : T.defaultDir;
    el.gameHint.classList.toggle("warn", !!view.customGameDir);

    // Settings
    if (document.activeElement !== el.username) {
      el.username.value = view.username || "";
    }
    if (view.memoryMB) {
      const value = String(view.memoryMB);
      if (el.memory.querySelector('option[value="' + value + '"]')) {
        el.memory.value = value;
      }
    }

    // Update
    const update = view.update;
    if (update) {
      el.update.hidden = !update.available;
      el.updateNote.textContent = update.message || "";
      el.updateNote.classList.toggle("warn", !!update.error && !update.available);
    } else {
      el.update.hidden = true;
    }

    // Action button
    if (view.running) {
      el.play.textContent = T.stop;
      el.play.disabled = false;
    } else if (view.busy) {
      el.play.textContent = T.cancelling;
      el.play.disabled = false;
    } else {
      el.play.textContent = T.play;
      el.play.disabled = false;
    }

    // Progress
    const showProgress = !!view.busy || (view.running && view.percent > 0 && view.percent < 100);
    el.progress.hidden = !showProgress;
    renderProgress({ percent: view.percent || 0 });
    el.stage.textContent = view.detail || view.stage || (view.running ? T.running : "");

    el.body.dataset.state = view.running ? "running" : view.busy ? "busy" : "idle";
  }

  function renderProgress(payload) {
    const incoming = Number(payload && payload.percent);
    if (Number.isFinite(incoming) && incoming > state.percent) {
      state.percent = Math.min(100, incoming);
    }
    if (!state.percent) state.percent = 0;
    el.bar.style.width = state.percent + "%";
    el.percent.textContent = Math.floor(state.percent) + "%";
  }

  function showBanner(text, code, actionable) {
    state.errorCode = code || "";
    el.bannerText.textContent = text || "";
    el.banner.hidden = !text;
    el.bannerAction.hidden = !actionable;
  }

  function explain(code, message) {
    const known = T.errors[code];
    return known ? known + (message ? " " + message : "") : message || code || "";
  }

  function showError(payload) {
    const code = (payload && payload.code) || "unknown";
    el.progress.hidden = true;
    state.percent = 0;
    el.bar.style.width = "0%";
    showBanner(explain(code, payload && payload.message), code, code === "integrity");
    if (state.view) {
      state.view.busy = false;
      el.play.textContent = T.play;
    }
  }

  function showExit(payload) {
    const code = payload && typeof payload.code === "number" ? payload.code : 0;
    el.progress.hidden = true;
    state.percent = 0;
    el.bar.style.width = "0%";
    if (code === 0) {
      showBanner(T.exited, "", false);
    } else {
      showBanner(T.exited + " (" + code + ")" + (payload && payload.message ? ": " + payload.message : ""), "", false);
    }
  }

  /* ---------- actions ---------- */

  async function togglePlay() {
    const view = state.view || {};
    if (view.running || view.busy) {
      el.play.disabled = true;
      await call("Cancel").catch(() => {});
      return;
    }
    showBanner("", "", false);
    state.percent = 0;
    el.bar.style.width = "0%";
    el.progress.hidden = false;
    el.play.disabled = true;
    try {
      const next = await call("Start");
      if (next) render(next);
    } catch (err) {
      el.play.disabled = false;
      showError({ code: "launch", message: String(err) });
    }
  }

  async function recheck() {
    el.recheck.textContent = lang === "en" ? "checking…" : "проверка…";
    try {
      await call("CheckIntegrity");
    } catch (err) {
      showError({ code: "integrity", message: String(err) });
    } finally {
      el.recheck.textContent = T.recheck;
    }
  }

  async function applyGameDir(value) {
    try {
      const next = await call("SetGameDir", value);
      if (next) render(next);
      el.gameDirInput.classList.remove("invalid");
    } catch (err) {
      el.gameDirInput.classList.add("invalid");
      el.gameHint.textContent = String(err);
      el.gameHint.classList.add("warn");
    }
  }

  function wire() {
    el.play.addEventListener("click", togglePlay);
    el.recheck.addEventListener("click", recheck);
    el.browse.addEventListener("click", async () => {
      try {
        const dir = await call("PickGameDir");
        if (dir) el.gameDirInput.value = dir;
      } catch (err) {
        el.gameHint.textContent = String(err);
        el.gameHint.classList.add("warn");
      }
    });
    el.gameDirInput.addEventListener("change", () => applyGameDir(el.gameDirInput.value.trim()));
    el.username.addEventListener("change", async () => {
      const next = await call("SetUsername", el.username.value.trim()).catch(() => null);
      if (next) render(next);
    });
    el.memory.addEventListener("change", async () => {
      const next = await call("SetMemory", Number(el.memory.value)).catch(() => null);
      if (next) render(next);
    });
    el.update.addEventListener("click", async () => {
      el.update.disabled = true;
      showBanner("", "", false);
      state.percent = 0;
      el.bar.style.width = "0%";
      el.progress.hidden = false;
      try {
        const next = await call("StartUpdate");
        if (next) render(next);
      } catch (err) {
        showError({ code: "update", message: String(err) });
      } finally {
        el.update.disabled = false;
      }
    });
    el.openInstall.addEventListener("click", () => call("OpenFolder", "install").catch(() => {}));
    el.openGame.addEventListener("click", () => call("OpenFolder", "game").catch(() => {}));
    el.openLogs.addEventListener("click", () => call("OpenFolder", "logs").catch(() => {}));
    el.bannerClose.addEventListener("click", () => showBanner("", "", false));
    el.bannerAction.addEventListener("click", async () => {
      showBanner("", "", false);
      try {
        const next = await call("ForceStart");
        if (next) render(next);
      } catch (err) {
        showError({ code: "launch", message: String(err) });
      }
    });
    el.minimise.addEventListener("click", () => call("Minimise").catch(() => {}));
    el.close.addEventListener("click", () => call("QuitApp").catch(() => {}));
  }

  function subscribe() {
    if (!eventsApi || !eventsApi.EventsOn) return;
    eventsApi.EventsOn("launcher:state", (next) => {
      if (next) render(next);
    });
    eventsApi.EventsOn("launcher:progress", (payload) => {
      if (!payload) return;
      el.progress.hidden = false;
      renderProgress(payload);
      if (payload.detail) el.stage.textContent = payload.detail;
      if (payload.stage) el.body.dataset.stage = payload.stage;
    });
    eventsApi.EventsOn("launcher:error", showError);
    eventsApi.EventsOn("launcher:exit", showExit);
    eventsApi.EventsOn("launcher:update", (payload) => {
      if (!payload) return;
      showBanner(
        lang === "en"
          ? "Updated to " + payload.version
          : "Обновлено до " + payload.version,
        "",
        false
      );
    });
  }

  /* ---------- design mock ---------- */

  const mock = {
    view: {
      launcherVersion: "1.0.0",
      clientVersion: "1.0.0",
      channel: "stable",
      installDir: "C:\\Users\\you\\AppData\\Local\\Nebula\\Client",
      gameDir: "C:\\Users\\you\\AppData\\Local\\Nebula\\Client",
      customGameDir: false,
      username: "Player",
      memoryMB: 2048,
      installed: true,
      installedAt: "2026-11-21T12:00:00Z",
      modJar: "mods/NebulaClient-1.0.0.jar",
      java: "C:\\Users\\you\\AppData\\Local\\Nebula\\runtime\\jdk8u402-b06-jre\\bin\\java.exe",
      javaVersion: "1.8.0_402",
      javaProblem: "",
      integrity: "ok",
      integrityDetail: "all 3 files match",
      prepared: false,
      busy: false,
      running: false,
      stage: "idle",
      percent: 0,
      detail: "",
      update: { configured: true, available: false, current: "1.0.0", latest: "1.0.0", message: "up to date" },
      skipIntegrity: false,
    },
    timer: null,
  };

  const mockListeners = {};
  const emitMock = (name, payload) => (mockListeners[name] || []).forEach((fn) => fn(payload));

  function mockCall(method, ...args) {
    switch (method) {
      case "Bootstrap":
      case "Refresh":
        return Promise.resolve(mock.view);
      case "SetUsername":
        mock.view.username = args[0];
        return Promise.resolve(mock.view);
      case "SetMemory":
        mock.view.memoryMB = args[0];
        return Promise.resolve(mock.view);
      case "SetGameDir":
        mock.view.gameDir = args[0];
        mock.view.customGameDir = !!args[0];
        return Promise.resolve(mock.view);
      case "PickGameDir":
        return Promise.resolve(mock.view.gameDir);
      case "CheckIntegrity":
        mock.view.integrity = "ok";
        mock.view.integrityDetail = "all 3 files match";
        emitMock("launcher:state", mock.view);
        return Promise.resolve(null);
      case "OpenFolder":
      case "Minimise":
      case "QuitApp":
        return Promise.resolve(null);
      case "Cancel":
        clearInterval(mock.timer);
        mock.timer = null;
        mock.view.busy = false;
        mock.view.running = false;
        emitMock("launcher:state", mock.view);
        return Promise.resolve(null);
      case "Start":
        return mockLaunch();
      case "ForceStart":
        return mockLaunch();
      case "StartUpdate":
        emitMock("launcher:error", {
          code: "update",
          message: "the design mock has no release to download",
        });
        return Promise.resolve(mock.view);
      default:
        return Promise.resolve(null);
    }
  }

  function mockLaunch() {
    clearInterval(mock.timer);
    let percent = 0;
    mock.view.busy = true;
    emitMock("launcher:state", mock.view);
    mock.timer = setInterval(() => {
      percent = Math.min(100, percent + Math.random() * 9 + 3);
      emitMock("launcher:progress", {
        stage: "prepare",
        percent,
        detail: percent < 55 ? "libraries" : percent < 90 ? "assets" : "starting Minecraft",
        bytesDone: Math.round((percent / 100) * 268435456),
        bytesTotal: 268435456,
      });
      if (percent >= 100) {
        clearInterval(mock.timer);
        mock.timer = null;
        mock.view.busy = false;
        mock.view.running = true;
        mock.view.percent = 100;
        emitMock("launcher:state", mock.view);
      }
    }, 150);
    return Promise.resolve(mock.view);
  }

  async function boot() {
    applyI18n();
    wire();

    if (!(await waitForBridge(4000))) {
      if (!MOCK_ALLOWED) {
        showError({ code: "launch", message: "window.go is undefined" });
        return;
      }
      isMock = true;
      eventsApi = {
        EventsOn: (name, cb) => {
          (mockListeners[name] = mockListeners[name] || []).push(cb);
        },
      };
    }

    subscribe();
    try {
      const initial = await call("Bootstrap");
      if (initial) render(initial);
    } catch (err) {
      console.warn("[nebula] bootstrap failed", err);
    }
  }

  boot();
})();
