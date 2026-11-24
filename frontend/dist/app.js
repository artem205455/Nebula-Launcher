/* Nebula Launcher UI.
 *
 * One screen, two columns: what is installed on the left, what the launcher may
 * change on the right. Everything the window shows comes from the Go side
 * (window.go.main.App.*) and from its events:
 *
 *   launcher:state     the whole State object, after anything changed
 *   launcher:progress  one progress snapshot
 *   launcher:error     a run failed, with a code the UI can explain
 *   launcher:exit      Minecraft exited
 *   launcher:update    a launcher update was applied
 *
 * The launcher installs and updates the client itself, so the client has its own
 * status, its own update button and its own version — the launcher's version is
 * a different thing and is shown as such.
 */
(() => {
  "use strict";

  const I18N = {
    ru: {
      play: "Играть",
      stop: "Остановить",
      cancelling: "Отмена…",
      installClient: "Установить клиент",
      updateClient: "Обновить клиент",
      recheck: "проверить",
      browse: "Обзор",
      dismiss: "скрыть",
      startAnyway: "всё равно запустить",
      launcher: "Лаунчер",
      client: "Клиент",
      integrity: "Целостность",
      java: "Java",
      gameDir: "Игровая папка",
      stages: {
        java: "Java 8",
        client: "Клиент",
        integrity: "Целостность",
        prepare: "Minecraft 1.8.9",
        launch: "Запуск",
      },
      settings: "Настройки",
      username: "Имя игрока",
      memory: "Память",
      openInstall: "Папка лаунчера",
      openGame: "Папка игры",
      logs: "Логи",
      clientStatus: {
        ready: "установлен",
        missing: "не установлен",
        broken: "повреждён",
      },
      integrityStatus: {
        ok: "файлы совпадают",
        mismatch: "файлы отличаются",
        unchecked: "не проверялось",
        "missing-manifest": "нет списка контрольных сумм",
        "not-installed": "не установлено",
        error: "проверка не удалась",
      },
      errors: {
        client: "Не удалось установить клиент. Проверьте интернет и повторите.",
        "not-installed": "Клиент не установлен в этой игровой папке.",
        integrity: "Файлы клиента изменились. Нажмите «Обновить клиент» или запустите игру всё равно.",
        java: "Не удалось подготовить Java 8. Проверьте подключение к интернету.",
        prepare: "Не удалось подготовить файлы Minecraft. Проверьте подключение и свободное место.",
        launch: "Minecraft не запустился.",
        "launcher-update": "Не удалось обновить лаунчер.",
        "game-dir": "Игровая папка недоступна для записи.",
        cancelled: "Запуск отменён.",
      },
      exited: "Minecraft закрыт",
      upToDate: "Обновлений нет",
      customDir: "Используется своя игровая папка.",
      defaultDir: "По умолчанию: %APPDATA%\\.nebula",
    },
    en: {
      play: "Play",
      stop: "Stop",
      cancelling: "Cancelling…",
      installClient: "Install client",
      updateClient: "Update client",
      recheck: "check",
      browse: "Browse",
      dismiss: "dismiss",
      startAnyway: "start anyway",
      launcher: "Launcher",
      client: "Client",
      integrity: "Integrity",
      java: "Java",
      gameDir: "Game folder",
      stages: {
        java: "Java 8",
        client: "Client",
        integrity: "Integrity",
        prepare: "Minecraft 1.8.9",
        launch: "Launch",
      },
      settings: "Settings",
      username: "Player name",
      memory: "Memory",
      openInstall: "Launcher folder",
      openGame: "Game folder",
      logs: "Logs",
      clientStatus: {
        ready: "installed",
        missing: "not installed",
        broken: "damaged",
      },
      integrityStatus: {
        ok: "files match",
        mismatch: "files differ",
        unchecked: "not checked",
        "missing-manifest": "no checksum manifest",
        "not-installed": "not installed",
        error: "the check failed",
      },
      errors: {
        client: "The client could not be installed. Check the connection and try again.",
        "not-installed": "The client is not installed in this game folder.",
        integrity: "The client files changed. Press Update client, or start anyway.",
        java: "A Java 8 runtime could not be prepared. Check the connection.",
        prepare: "Minecraft files could not be prepared. Check the connection and free space.",
        launch: "Minecraft did not start.",
        "launcher-update": "The launcher could not be updated.",
        "game-dir": "The game folder is not writable.",
        cancelled: "The launch was cancelled.",
      },
      exited: "Minecraft closed",
      upToDate: "No updates",
      customDir: "Using a custom game folder.",
      defaultDir: "Default: %APPDATA%\\.nebula",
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
    launcherValue: $("#launcher-value"),
    launcherSub: $("#launcher-sub"),
    launcherUpdate: $("#launcher-update"),
    clientValue: $("#client-value"),
    clientSub: $("#client-sub"),
    clientAction: $("#client-action"),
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
    play: $("#play"),
    progress: $("#progress"),
    bar: $("#bar"),
    percent: $("#percent"),
    speed: $("#speed"),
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
    maximise: $("#btn-max"),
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

    el.launcherVersion.textContent = "v" + (view.launcherVersion || "");
    el.launcherValue.textContent = (view.launcherLatest || view.launcherVersion || "—");
    const launcherBits = [];
    if (view.installedAt) launcherBits.push("установлен " + view.installedAt.slice(0, 10));
    if (view.launcherUpdate && view.launcherUpdate.available) launcherBits.push("доступно " + view.launcherUpdate.latest);
    setSub(el.launcherSub, launcherBits.join(" · "), view.launcherUpdate && view.launcherUpdate.available ? "ok" : "");
    el.launcherUpdate.hidden = !(view.launcherUpdate && view.launcherUpdate.available);

    // Client
    const status = view.clientStatus || "missing";
    const version = view.clientVersion ? "Nebula Client " + view.clientVersion : T.clientStatus[status] || status;
    el.clientValue.textContent = version;
    setSub(
      el.clientSub,
      view.clientDetail || "",
      status === "ready" ? "ok" : status === "missing" ? "warn" : "warn"
    );
    const canInstall = status !== "ready" || (view.clientUpdate && view.clientUpdate.available);
    el.clientAction.hidden = !canInstall;
    el.clientAction.textContent = status === "ready" ? T.updateClient : T.installClient;
    el.clientAction.disabled = !!view.busy || !!view.running;

    // Integrity
    const integrity = view.integrity || "unchecked";
    el.integrity.textContent = T.integrityStatus[integrity] || integrity;
    setSub(
      el.integrityDetail,
      view.integrityDetail || "",
      integrity === "ok" ? "ok" : integrity === "mismatch" || integrity === "error" ? "warn" : ""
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

    el.updateNote.textContent =
      (view.clientUpdate && view.clientUpdate.message) || (view.launcherUpdate && view.launcherUpdate.message) || "";
    el.updateNote.classList.toggle(
      "warn",
      !!((view.clientUpdate && view.clientUpdate.configured === false) ||
         (view.launcherUpdate && view.launcherUpdate.configured === false))
    );

    // Action button
    if (view.running) {
      el.play.textContent = T.stop;
    } else if (view.busy) {
      el.play.textContent = T.cancelling;
    } else {
      el.play.textContent = T.play;
    }
    el.play.disabled = false;

    const showProgress = !!view.busy || (view.running && view.percent > 0 && view.percent < 100);
    el.progress.hidden = !showProgress;
    renderProgress({
      percent: view.percent || 0,
      speedBps: view.speedBps,
      etaSeconds: view.etaSeconds,
    });
    el.stage.textContent = view.detail || T.stages[view.stage] || view.stage || (view.running ? "Minecraft" : "");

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
    // The speed and the time left only exist while something is downloading;
    // a step that unpacks or starts the game shows neither.
    el.speed.textContent = formatRate(payload && payload.speedBps, payload && payload.etaSeconds);
  }

  function formatRate(bytesPerSecond, etaSeconds) {
    const parts = [];
    const bytes = Number(bytesPerSecond);
    if (Number.isFinite(bytes) && bytes > 0) {
      const units = lang === "en" ? ["B/s", "KB/s", "MB/s", "GB/s"] : ["Б/с", "КБ/с", "МБ/с", "ГБ/с"];
      let value = bytes;
      let unit = 0;
      while (value >= 1024 && unit < units.length - 1) {
        value /= 1024;
        unit += 1;
      }
      const digits = unit === 0 || value >= 100 ? 0 : 1;
      const text = value.toFixed(digits);
      parts.push((lang === "en" ? text : text.replace(".", ",")) + " " + units[unit]);
    }
    const eta = Number(etaSeconds);
    if (Number.isFinite(eta) && eta > 0) {
      if (eta < 60) {
        parts.push(eta + (lang === "en" ? " s" : " с"));
      } else {
        parts.push(Math.round(eta / 60) + (lang === "en" ? " min" : " мин"));
      }
    }
    return parts.join(" · ");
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
    el.speed.textContent = "";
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
    el.speed.textContent = "";
    showBanner(
      code === 0
        ? T.exited
        : T.exited + " (" + code + ")" + (payload && payload.message ? ": " + payload.message : ""),
      "",
      false
    );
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

  async function installClient() {
    showBanner("", "", false);
    state.percent = 0;
    el.bar.style.width = "0%";
    el.progress.hidden = false;
    el.clientAction.disabled = true;
    try {
      const next = await call("InstallClient");
      if (next) render(next);
    } catch (err) {
      showError({ code: "client", message: String(err) });
    } finally {
      el.clientAction.disabled = false;
    }
  }

  async function updateLauncher() {
    showBanner("", "", false);
    el.launcherUpdate.disabled = true;
    try {
      const next = await call("UpdateLauncher");
      if (next) render(next);
    } catch (err) {
      showError({ code: "launcher-update", message: String(err) });
    } finally {
      el.launcherUpdate.disabled = false;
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
    el.clientAction.addEventListener("click", installClient);
    el.launcherUpdate.addEventListener("click", updateLauncher);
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
    if (el.maximise) el.maximise.addEventListener("click", () => call("ToggleMaximise").catch(() => {}));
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
      const stage = payload.detail || T.stages[payload.stage] || payload.stage;
      if (stage) el.stage.textContent = stage;
      if (payload.stage) el.body.dataset.stage = payload.stage;
    });
    eventsApi.EventsOn("launcher:error", showError);
    eventsApi.EventsOn("launcher:exit", showExit);
    eventsApi.EventsOn("launcher:update", (payload) => {
      if (!payload) return;
      showBanner(
        lang === "en" ? "Launcher updated to " + payload.version + " — restart it" : "Лаунчер обновлён до " + payload.version + " — перезапустите",
        "",
        false
      );
    });
  }

  /* ---------- design mock ---------- */

  const mock = {
    view: {
      launcherVersion: "1.0.0",
      launcherLatest: "1.0.0",
      launcherUpdate: { component: "launcher", configured: true, available: false, current: "1.0.0", latest: "1.0.0", message: "up to date" },
      clientVersion: "1.0.0",
      clientStatus: "ready",
      clientDetail: "client 1.0.0 installed",
      clientLatest: "1.0.0",
      clientUpdate: { component: "client", configured: true, available: false, current: "1.0.0", latest: "1.0.0", message: "up to date" },
      channel: "stable",
      installDir: "C:\\Users\\you\\AppData\\Local\\Nebula\\Client",
      gameDir: "C:\\Users\\you\\AppData\\Roaming\\.nebula",
      customGameDir: false,
      username: "Player",
      memoryMB: 2048,
      installed: true,
      installedAt: "2026-11-21T12:00:00Z",
      modJar: "C:\\Users\\you\\AppData\\Roaming\\.nebula\\mods\\NebulaClient-1.0.0.jar",
      java: "C:\\Users\\you\\AppData\\Local\\Nebula\\runtime\\jdk8u402-b06-jre\\bin\\java.exe",
      javaVersion: "1.8.0_402",
      javaProblem: "",
      integrity: "ok",
      integrityDetail: "all 1 files match",
      prepared: false,
      busy: false,
      running: false,
      stage: "idle",
      percent: 0,
      detail: "",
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
      case "InstallClient":
        mock.view.clientVersion = "1.0.1";
        mock.view.clientDetail = "client 1.0.1 installed";
        mock.view.clientUpdate = null;
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "UpdateLauncher":
        emitMock("launcher:error", { code: "launcher-update", message: "the design mock has no release" });
        return Promise.resolve(mock.view);
      case "Start":
      case "ForceStart":
        return mockLaunch();
      default:
        return Promise.resolve(null);
    }
  }

  function mockLaunch() {
    clearInterval(mock.timer);
    let percent = 0;
    // The same five steps the launcher runs, in the same order, so the design
    // mock shows the stages the real sequence has.
    const ladder = [
      { until: 20, stage: "java", detail: "looking for Java 8", bytes: 60 << 20 },
      { until: 42, stage: "client", detail: "downloading client 1.0.0", bytes: 4 << 20 },
      { until: 48, stage: "integrity", detail: "verifying the client", bytes: 0 },
      { until: 94, stage: "prepare", detail: "libraries", bytes: 120 << 20 },
      { until: 100, stage: "launch", detail: "starting Minecraft", bytes: 0 },
    ];
    mock.view.busy = true;
    emitMock("launcher:state", mock.view);
    mock.timer = setInterval(() => {
      percent = Math.min(100, percent + Math.random() * 9 + 3);
      const rung = ladder.find((item) => percent <= item.until) || ladder[ladder.length - 1];
      const speed = rung.bytes ? 6.4 * 1024 * 1024 : 0;
      mock.view.percent = percent;
      mock.view.stage = rung.stage;
      mock.view.detail = rung.detail;
      mock.view.speedBps = speed;
      mock.view.etaSeconds = speed ? Math.round(((100 - percent) / 100) * 12) : 0;
      emitMock("launcher:progress", {
        stage: rung.stage,
        percent,
        detail: rung.detail,
        bytesDone: rung.bytes ? Math.round((percent / 100) * rung.bytes) : 0,
        bytesTotal: rung.bytes,
        speedBps: speed,
        etaSeconds: mock.view.etaSeconds,
      });
      if (percent >= 100) {
        clearInterval(mock.timer);
        mock.timer = null;
        mock.view.busy = false;
        mock.view.running = true;
        mock.view.percent = 100;
        mock.view.stage = "running";
        mock.view.detail = "Minecraft is running";
        mock.view.speedBps = 0;
        mock.view.etaSeconds = 0;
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
