/* Nebula Launcher UI.
 *
 * One window, five pages, one state object. Everything on screen comes from the
 * Go side (window.go.main.App.*) and from its events:
 *
 *   launcher:state     the whole State object, after anything changed
 *   launcher:progress  one progress snapshot of the one-click play
 *   launcher:error     a run failed, with a code the UI explains
 *   launcher:exit      Minecraft exited, with its exit code
 *   launcher:update    a launcher update was applied
 *
 * Nothing is invented here. Every control calls a bound method, and a control
 * whose feature is not in the backend is not in the window.
 */

(() => {
  "use strict";

  /* --------------------------------- i18n --------------------------------- */

  const I18N = {
    ru: {
      nav: { label: "Разделы", home: "Главная", news: "Новости", versions: "Версии", settings: "Настройки", about: "О лаунчере" },
      window: { minimise: "Свернуть", maximise: "Развернуть", close: "Закрыть" },
      common: { cancel: "Отмена", continue: "Продолжить" },
      side: { note: "Minecraft 1.8.9 · Forge 11.15.1.2318", ready: "Готов к запуску", setup: "Требуется установка", running: "Игра запущена", busy: "Идёт подготовка" },
      home: {
        eyebrow: "Лаунчер Nebula",
        title: "С возвращением, ",
        refresh: "Обновить",
        play: "Играть",
        cancel: "Отмена",
        stop: "Остановить",
        hintFirst: "Первое нажатие установит клиент и Minecraft",
        hintReady: "Всё готово — Minecraft запустится сразу",
        hintRunning: "Игра работает. Лаунчер можно закрыть",
        stReady: "Готов к запуску",
        stSetup: "Требуется установка",
        stBusy: "Идёт подготовка",
        stRunning: "Minecraft запущен",
        heroMissing: "Клиент не установлен",
        heroBusy: "Подготовка запуска",
        heroRunning: "Minecraft работает",
        stopped: "Игра остановлена",
        stopTitle: "Остановить игру?",
        stopText: "Minecraft закроется, не сохранив несохранённый прогресс в мире.",
      },
      cards: {
        client: "Клиент",
        integrity: "Целостность",
        java: "Java",
        folder: "Игровая папка",
        check: "Проверить файлы",
        change: "Изменить",
        javaDetails: "Подробнее",
        installClient: "Установить клиент",
        updateClient: "Обновить клиент",
        installed: "установлен",
        missing: "не установлен",
        broken: "повреждён",
        customDir: "Своя папка",
        defaultDir: "По умолчанию",
        notFound: "не найдена",
      },
      integrity: {
        ok: "Файлы совпадают",
        mismatch: "Файлы отличаются",
        unchecked: "Не проверялось",
        "missing-manifest": "Нет списка контрольных сумм",
        "not-installed": "Клиент не установлен",
        error: "Проверка не удалась",
      },
      stage: { java: "Java 8", client: "Клиент", integrity: "Целостность", prepare: "Minecraft 1.8.9", launch: "Запуск" },
      news: {
        eyebrow: "Выпуски",
        title: "Что нового",
        sub: "Заметки из подписанных релизов Nebula",
        refresh: "Проверить выпуски",
        empty: "Проверьте выпуски, чтобы увидеть, что изменилось.",
        client: "Клиент",
        launcher: "Лаунчер",
        noNotes: "Заметок к выпуску нет.",
        upToDate: "установлено",
        released: "выпущен",
      },
      versions: {
        eyebrow: "Сборка",
        title: "Версии",
        sub: "Что установлено сейчас и что опубликовано",
        refresh: "Обновить",
        installed: "Установлено",
        channel: "канал",
        launcher: "Nebula Launcher",
        launcherHint: "Обновляет сам себя из подписанного манифеста",
        client: "Nebula Client",
        clientHint: "Мод внутри Minecraft, обновляется лаунчером",
        minecraft: "Minecraft",
        minecraftHint: "Версия игры, которую готовит лаунчер",
        forge: "Forge",
        forgeHint: "Загрузчик модов для 1.8.9",
        java: "Java 8",
        javaHint: "Рантайм, на котором работает игра",
        none: "не установлено",
        notFound: "не найдена",
      },
      settings: {
        eyebrow: "Лаунчер",
        title: "Настройки",
        sub: "Изменения применяются сразу и переживают перезапуск",
        game: "Игра",
        launcherTab: "Лаунчер",
        advanced: "Дополнительно",
        nickname: "Имя игрока",
        nicknameHint: "Оффлайн-профиль Minecraft, до 16 символов",
        memory: "Память",
        memoryHint: "Сколько памяти получает Minecraft при запуске",
        memoryValue: "2 ГБ хватает для 1.8.9 с модулями клиента",
        gameDir: "Игровая папка",
        gameDirHint: "Моды, миры, скриншоты и настройки клиента",
        browse: "Обзор",
        openGame: "Открыть папку",
        minecraft: "Minecraft",
        minecraftHint: "Версия игры и Forge, которую готовит лаунчер",
        checkFiles: "Проверить файлы клиента",
        language: "Язык",
        languageHint: "Язык интерфейса лаунчера",
        launcherVersion: "Версия лаунчера",
        launcherVersionHint: "Обновления лаунчера выходят отдельно от клиента",
        checkLauncher: "Проверить обновление",
        updateLauncher: "Обновить лаунчер",
        startup: "Поведение при запуске",
        startupHint: "Как лаунчер и игра живут вместе",
        startupDetach: "Игра продолжает работать, когда лаунчер закрыт",
        startupJava: "Java 8 находится или скачивается при первом нажатии «Играть»",
        startupCancel: "«Отмена» останавливает загрузку между этапами",
        java: "Java 8",
        javaHint: "Minecraft 1.8.9 работает только на Java 8",
        refreshJava: "Найти заново",
        logs: "Логи",
        logsHint: "Что делает лаунчер и что пишет игра",
        openLogs: "Открыть лог",
        diagnostics: "Диагностика",
        diagnosticsHint: "Для отчёта о проблеме",
        openInstall: "Папка лаунчера",
        recheck: "Проверить файлы",
      },
      about: {
        eyebrow: "О лаунчере",
        title: "Nebula Launcher",
        sub: "Среднее звено между установщиком и клиентом",
        description:
          "Лаунчер, который ставит и обновляет Nebula Client, готовит Minecraft 1.8.9 Forge, находит Java 8 и запускает игру с загруженным модом.",
        versions: "Версии",
        launcher: "Лаунчер",
        client: "Клиент",
        minecraft: "Minecraft",
        forge: "Forge",
        platform: "Платформа",
        folders: "Папки",
        installDir: "Лаунчер",
        gameDir: "Игра",
        logFile: "Лог",
        openInstall: "Открыть лаунчер",
        openGame: "Открыть игру",
        openLogs: "Открыть лог",
        agreement: "Соглашение",
        agreementText:
          "Установщик ставит лаунчер, лаунчер ставит клиент, клиент работает внутри игры. Каждый из трёх репозиториев владеет своими файлами и не трогает чужие.",
        license: "Apache License 2.0",
      },
      account: {
        none: "Не выполнен вход",
        signIn: "Войти через Microsoft",
        signOut: "Выйти",
        refresh: "Обновить сессию",
        waiting: "Ожидание входа в браузере…",
        cancel: "Отменить вход",
        licensed: "Minecraft Java Edition подтверждён",
        unlicensed: "Minecraft Java Edition не приобретён",
        playFirst: "Войдите через Microsoft, чтобы играть",
      },
      banner: { title: "Не удалось запустить", startAnyway: "Запустить всё равно" },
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
        unknown: "Что-то пошло не так.",
        account: "Microsoft не подтвердил вход. Войдите снова.",
        "account-cancelled": "Вход отменён.",
        "account-license": "Этот аккаунт Microsoft не владеет Minecraft Java Edition.",
        "account-profile": "У этого аккаунта нет профиля Minecraft Java.",
        "account-app": "Microsoft не одобрил это приложение для Minecraft Services. Это не ошибка пароля.",
        "account-xbox": "У этого аккаунта нет профиля Xbox.",
        "account-config": "В этой сборке нет Microsoft Client ID.",
        "account-again": "Код входа истёк или уже использован. Войдите снова.",
        "account-expired": "Сессия Minecraft истекла. Войдите снова.",
      },
      toasts: {
        saved: "Настройки сохранены",
        checked: "Проверка завершена",
        updated: "Лаунчер обновлён — перезапустите его",
        exited: "Minecraft закрыт",
      },
    },
    en: {
      nav: { label: "Sections", home: "Home", news: "News", versions: "Versions", settings: "Settings", about: "About" },
      window: { minimise: "Minimise", maximise: "Maximise", close: "Close" },
      common: { cancel: "Cancel", continue: "Continue" },
      side: { note: "Minecraft 1.8.9 · Forge 11.15.1.2318", ready: "Ready to play", setup: "Setup required", running: "Game running", busy: "Preparing" },
      home: {
        eyebrow: "Nebula Launcher",
        title: "Welcome back, ",
        refresh: "Refresh",
        play: "Play",
        cancel: "Cancel",
        stop: "Stop",
        hintFirst: "The first press installs the client and Minecraft",
        hintReady: "Everything is ready — Minecraft starts at once",
        hintRunning: "The game is running. The launcher can be closed",
        stReady: "Ready to play",
        stSetup: "Setup required",
        stBusy: "Preparing",
        stRunning: "Minecraft is running",
        heroMissing: "The client is not installed",
        heroBusy: "Preparing the launch",
        heroRunning: "Minecraft is running",
        stopped: "The game was stopped",
        stopTitle: "Stop the game?",
        stopText: "Minecraft will close without saving unsaved progress in the world.",
      },
      cards: {
        client: "Client",
        integrity: "Integrity",
        java: "Java",
        folder: "Game folder",
        check: "Check files",
        change: "Change",
        javaDetails: "Details",
        installClient: "Install client",
        updateClient: "Update client",
        installed: "installed",
        missing: "not installed",
        broken: "damaged",
        customDir: "Custom folder",
        defaultDir: "Default",
        notFound: "not found",
      },
      integrity: {
        ok: "Files match",
        mismatch: "Files differ",
        unchecked: "Not checked",
        "missing-manifest": "No checksum manifest",
        "not-installed": "Client not installed",
        error: "The check failed",
      },
      stage: { java: "Java 8", client: "Client", integrity: "Integrity", prepare: "Minecraft 1.8.9", launch: "Launch" },
      news: {
        eyebrow: "Releases",
        title: "What's new",
        sub: "Notes from the signed Nebula releases",
        refresh: "Check releases",
        empty: "Check the releases to see what changed.",
        client: "Client",
        launcher: "Launcher",
        noNotes: "This release has no notes.",
        upToDate: "installed",
        released: "released",
      },
      versions: {
        eyebrow: "Build",
        title: "Versions",
        sub: "What is installed now and what is published",
        refresh: "Refresh",
        installed: "Installed",
        channel: "channel",
        launcher: "Nebula Launcher",
        launcherHint: "Updates itself from the signed manifest",
        client: "Nebula Client",
        clientHint: "The mod inside Minecraft, updated by the launcher",
        minecraft: "Minecraft",
        minecraftHint: "The game version the launcher prepares",
        forge: "Forge",
        forgeHint: "The mod loader for 1.8.9",
        java: "Java 8",
        javaHint: "The runtime the game runs on",
        none: "not installed",
        notFound: "not found",
      },
      settings: {
        eyebrow: "Launcher",
        title: "Settings",
        sub: "Changes apply at once and survive a restart",
        game: "Game",
        launcherTab: "Launcher",
        advanced: "Advanced",
        nickname: "Player name",
        nicknameHint: "The offline Minecraft profile, up to 16 characters",
        memory: "Memory",
        memoryHint: "How much memory Minecraft gets when it starts",
        memoryValue: "2 GB is enough for 1.8.9 with the client's modules",
        gameDir: "Game folder",
        gameDirHint: "Mods, worlds, screenshots and the client's settings",
        browse: "Browse",
        openGame: "Open folder",
        minecraft: "Minecraft",
        minecraftHint: "The game version and Forge the launcher prepares",
        checkFiles: "Check the client files",
        language: "Language",
        languageHint: "The launcher's interface language",
        launcherVersion: "Launcher version",
        launcherVersionHint: "Launcher releases ship separately from the client",
        checkLauncher: "Check for updates",
        updateLauncher: "Update the launcher",
        startup: "Startup behaviour",
        startupHint: "How the launcher and the game live together",
        startupDetach: "The game keeps running when the launcher is closed",
        startupJava: "Java 8 is found or downloaded at the first press of Play",
        startupCancel: "Cancel stops a download between stages",
        java: "Java 8",
        javaHint: "Minecraft 1.8.9 runs on Java 8 only",
        refreshJava: "Find it again",
        logs: "Logs",
        logsHint: "What the launcher does and what the game prints",
        openLogs: "Open the log",
        diagnostics: "Diagnostics",
        diagnosticsHint: "For a problem report",
        openInstall: "Launcher folder",
        recheck: "Check files",
      },
      about: {
        eyebrow: "About",
        title: "Nebula Launcher",
        sub: "The middle link between the installer and the client",
        description:
          "The launcher that installs and updates Nebula Client, prepares Minecraft 1.8.9 Forge, provides Java 8 and starts the game with the mod loaded.",
        versions: "Versions",
        launcher: "Launcher",
        client: "Client",
        minecraft: "Minecraft",
        forge: "Forge",
        platform: "Platform",
        folders: "Folders",
        installDir: "Launcher",
        gameDir: "Game",
        logFile: "Log",
        openInstall: "Open the launcher",
        openGame: "Open the game",
        openLogs: "Open the log",
        agreement: "Agreement",
        agreementText:
          "The installer puts the launcher on disk, the launcher installs the client, the client runs inside the game. Each of the three repositories owns its files and touches nobody else's.",
        license: "Apache License 2.0",
      },
      account: {
        none: "Not signed in",
        signIn: "Sign in with Microsoft",
        signOut: "Sign out",
        refresh: "Refresh the session",
        waiting: "Waiting for the browser…",
        cancel: "Cancel the sign-in",
        licensed: "Minecraft Java Edition confirmed",
        unlicensed: "Minecraft Java Edition is not owned",
        playFirst: "Sign in with Microsoft to play",
      },
      banner: { title: "The launch failed", startAnyway: "Start anyway" },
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
        unknown: "Something went wrong.",
        account: "Microsoft did not confirm the sign-in. Sign in again.",
        "account-cancelled": "The sign-in was cancelled.",
        "account-license": "This Microsoft account does not own Minecraft Java Edition.",
        "account-profile": "This account has no Minecraft Java profile.",
        "account-app": "Microsoft has not approved this application for Minecraft Services. This is not a wrong password.",
        "account-xbox": "This account has no Xbox profile.",
        "account-config": "This build has no Microsoft Client ID.",
        "account-again": "The sign-in code expired or was already used. Sign in again.",
        "account-expired": "The Minecraft session expired. Sign in again.",
      },
      toasts: {
        saved: "Settings saved",
        checked: "The check finished",
        updated: "The launcher was updated — restart it",
        exited: "Minecraft closed",
      },
    },
  };

  /* -------------------------------- bridge -------------------------------- */

  let bridge = null;
  let eventsApi = null;
  let isMock = false;

  const MOCK_ALLOWED = location.protocol === "file:" || new URLSearchParams(location.search).has("mock");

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
    throw new Error("the launcher backend is not available");
  }

  /* --------------------------------- dom ---------------------------------- */

  const $ = (selector) => document.querySelector(selector);
  const $$ = (selector) => Array.from(document.querySelectorAll(selector));

  const el = {
    body: document.body,
    titlebarVersion: $("#titlebar-version"),
    sideBrandVersion: $("#side-brand-version"),
    sideAvatar: $("#side-avatar"),
    sideUsername: $("#side-username"),
    sideStatus: $("#side-status"),
    sideStatusDot: $("#side-status-dot"),

    homeHello: $("#home-hello"),
    homeSub: $("#home-sub"),
    homeRefresh: $("#home-refresh"),
    heroClient: $("#hero-client"),
    heroLine: $("#hero-line"),
    heroStatus: $("#hero-status"),
    heroDot: $("#hero-dot"),
    heroTagMc: $("#hero-tag-mc"),
    heroTagForge: $("#hero-tag-forge"),
    heroTagJava: $("#hero-tag-java"),
    play: $("#play"),
    playLabel: $("#play-label"),
    launchHint: $("#launch-hint"),

    progress: $("#progress"),
    stage: $("#stage"),
    speed: $("#speed"),
    percent: $("#percent"),
    bar: $("#bar"),
    progressDetail: $("#progress-detail"),
    cancel: $("#cancel"),

    banner: $("#banner"),
    bannerTitle: $("#banner-title"),
    bannerText: $("#banner-text"),
    bannerAction: $("#banner-action"),
    bannerClose: $("#banner-close"),

    clientState: $("#client-state"),
    clientValue: $("#client-value"),
    clientSub: $("#client-sub"),
    clientAction: $("#client-action"),
    integrityState: $("#integrity-state"),
    integrityValue: $("#integrity-value"),
    integritySub: $("#integrity-sub"),
    recheck: $("#recheck"),
    javaState: $("#java-state"),
    javaValue: $("#java-value"),
    javaSub: $("#java-sub"),
    folderState: $("#folder-state"),
    folderValue: $("#folder-value"),
    folderSub: $("#folder-sub"),

    newsList: $("#news-list"),
    newsEmpty: $("#news-empty"),
    newsRefresh: $("#news-refresh"),
    versionsList: $("#versions-list"),
    versionsRefresh: $("#versions-refresh"),

    sideFace: $("#side-face"),
    sideAvatar: $("#side-avatar"),
    heroFace: $("#hero-face"),
    heroAccount: $("#hero-account"),
    heroSignIn: $("#hero-signin"),
    heroSignOut: $("#hero-signout"),
    accountName: $("#account-name"),
    accountUuid: $("#account-uuid"),
    accountLicense: $("#account-license"),
    accountSignIn: $("#account-signin"),
    accountSignOut: $("#account-signout"),
    accountRefresh: $("#account-refresh"),
    accountSwitch: $("#account-switch"),
    memory: $("#memory"),
    setGameDir: $("#set-game-dir"),
    settingsBrowse: $("#settings-browse"),
    gameHint: $("#game-hint"),
    settingsOpenGame: $("#settings-open-game"),
    setMc: $("#set-mc"),
    settingsCheckClient: $("#settings-check-client"),
    language: $("#language"),
    languageHint: $("#language-hint"),
    setLauncher: $("#set-launcher"),
    settingsCheckLauncher: $("#settings-check-launcher"),
    settingsUpdateLauncher: $("#settings-update-launcher"),
    launcherHint: $("#launcher-hint"),
    setJava: $("#set-java"),
    setJavaPath: $("#set-java-path"),
    setJavaProblem: $("#set-java-problem"),
    settingsRefreshJava: $("#settings-refresh-java"),
    setLogFile: $("#set-log-file"),
    settingsOpenLogs: $("#settings-open-logs"),
    setPlatform: $("#set-platform"),
    setInstallDir: $("#set-install-dir"),
    setIntegrity: $("#set-integrity"),
    settingsOpenInstall: $("#settings-open-install"),
    settingsRecheck: $("#settings-recheck"),

    aboutVersion: $("#about-version"),
    aboutClient: $("#about-client"),
    aboutMc: $("#about-mc"),
    aboutForge: $("#about-forge"),
    aboutPlatform: $("#about-platform"),
    aboutInstall: $("#about-install"),
    aboutGame: $("#about-game"),
    aboutLog: $("#about-log"),

    toasts: $("#toasts"),
    modal: $("#modal"),
    modalTitle: $("#modal-title"),
    modalText: $("#modal-text"),
    modalCancel: $("#modal-cancel"),
    modalConfirm: $("#modal-confirm"),

    minimise: $("#btn-min"),
    maximise: $("#btn-max"),
    close: $("#btn-close"),
  };

  /* --------------------------------- state -------------------------------- */

  const app = {
    view: null,
    page: "home",
    tab: "game",
    percent: 0,
    lang: "ru",
    langChosen: false,
    info: { client: null, launcher: null },
    checked: false,
  };

  /* --------------------------------- text --------------------------------- */

  function pick(dict, key) {
    return key.split(".").reduce((node, part) => (node && typeof node === "object" ? node[part] : undefined), dict);
  }

  function t(key) {
    const value = pick(I18N[app.lang], key);
    if (typeof value === "string") return value;
    const fallback = pick(I18N.ru, key);
    return typeof fallback === "string" ? fallback : key;
  }

  function applyLanguage() {
    document.documentElement.lang = app.lang;
    for (const node of $$("[data-i18n]")) {
      const key = node.getAttribute("data-i18n");
      if (!node.hasAttribute("data-i18n-default")) node.setAttribute("data-i18n-default", node.textContent);
      const value = pick(I18N[app.lang], key);
      node.textContent = typeof value === "string" ? value : node.getAttribute("data-i18n-default");
    }
    for (const node of $$("[data-i18n-title]")) {
      const key = node.getAttribute("data-i18n-title");
      if (!node.hasAttribute("data-i18n-title-default")) {
        node.setAttribute("data-i18n-title-default", node.getAttribute("title") || "");
      }
      const value = pick(I18N[app.lang], key);
      node.setAttribute("title", typeof value === "string" ? value : node.getAttribute("data-i18n-title-default"));
    }
    for (const node of $$("[data-i18n-aria]")) {
      const value = pick(I18N[app.lang], node.getAttribute("data-i18n-aria"));
      if (typeof value === "string") node.setAttribute("aria-label", value);
    }
  }

  function icon(name) {
    return '<svg class="icon"><use href="#i-' + name + '"></use></svg>';
  }

  function setText(node, text) {
    if (node && node.textContent !== text) node.textContent = text;
  }

  function setPill(node, text, tone) {
    if (!node) return;
    setText(node, text);
    node.classList.remove("is-ok", "is-warn", "is-bad");
    if (tone) node.classList.add("is-" + tone);
  }

  function show(node, visible) {
    if (node) node.hidden = !visible;
  }


  /* ------------------------------- rendering ------------------------------ */

  function integrityLabel(view) {
    return t("integrity." + (view.integrity || "unchecked"));
  }

  function clientReady(view) {
    return !!view && view.clientStatus === "ready";
  }

  function overall(view) {
    if (!view) return { tone: "warn", text: t("side.setup") };
    if (view.running) return { tone: "ok", text: t("side.running") };
    if (view.busy) return { tone: "busy", text: t("side.busy") };
    if (clientReady(view) && view.java && view.integrity !== "mismatch") {
      return { tone: "ok", text: t("side.ready") };
    }
    return { tone: "warn", text: t("side.setup") };
  }

  function stageLabel(stage) {
    return t("stage." + (stage || "java"));
  }

  function render(view) {
    if (!view) return;
    app.view = view;

    if (view.language) {
      app.lang = view.language;
    } else if (!app.langChosen) {
      app.lang = (navigator.language || "ru").toLowerCase().startsWith("en") ? "en" : "ru";
    }
    applyLanguage();

    const state = overall(view);
    setText(el.titlebarVersion, "v" + (view.launcherVersion || ""));
    setText(el.sideBrandVersion, "v" + (view.launcherVersion || "") + " · " + (view.channel || "stable"));
    setText(el.sideUsername, view.username || "Player");
    setText(el.sideAvatar, (view.username || "P").slice(0, 1));
    setText(el.sideStatus, state.text);
    if (el.sideStatusDot) el.sideStatusDot.dataset.tone = state.tone;
    el.body.dataset.state = view.running ? "running" : view.busy ? "busy" : "idle";

    renderHero(view, state);
    renderCards(view);
    renderAccount(view);
    renderSettings(view);
    renderAbout(view);
    renderVersions();
    renderNews();
    renderProgress({ percent: view.percent || 0, speedBps: view.speedBps, etaSeconds: view.etaSeconds });
  }

  function renderHero(view, state) {
    setText(el.homeHello, view.username || "Player");
    const channel = view.channel || "stable";
    if (clientReady(view)) {
      setText(el.homeSub, "Nebula Client " + (view.clientVersion || "") + " · " + channel);
    } else {
      setText(el.homeSub, t("cards.client") + " " + t("cards.missing") + " · " + channel);
    }

    setText(el.heroClient, "v" + (view.launcherVersion || ""));
    if (el.heroDot) el.heroDot.dataset.tone = state.tone;

    if (view.running) {
      setText(el.heroStatus, t("home.stRunning"));
      setText(el.heroLine, t("home.heroRunning"));
    } else if (view.busy) {
      setText(el.heroStatus, t("home.stBusy"));
      setText(el.heroLine, t("home.heroBusy") + " · " + stageLabel(view.stage));
    } else if (clientReady(view)) {
      setText(el.heroStatus, t("home.stReady"));
      setText(el.heroLine, "Nebula Client " + (view.clientVersion || "") + " · " + t("cards.installed"));
    } else {
      setText(el.heroStatus, t("home.stSetup"));
      setText(el.heroLine, t("home.heroMissing"));
    }

    setText(el.heroTagMc, "Minecraft " + (view.minecraftVersion || "1.8.9"));
    setText(el.heroTagForge, "Forge " + (view.forgeVersion || "11.15.1.2318"));
    if (view.java) {
      setText(el.heroTagJava, "Java " + (view.javaVersion || "8"));
      el.heroTagJava.classList.remove("is-muted");
      el.heroTagJava.classList.add("is-ready");
    } else {
      setText(el.heroTagJava, "Java " + t("cards.notFound"));
      el.heroTagJava.classList.remove("is-ready");
      el.heroTagJava.classList.add("is-muted");
    }

    const mode = view.running ? "running" : view.busy ? "busy" : clientReady(view) && view.java ? "play" : "setup";
    el.play.dataset.mode = mode;
    const label = view.running ? t("home.stop") : view.busy ? t("home.cancel") : t("home.play");
    el.play.innerHTML =
      '<span class="play-icon">' + icon(view.running ? "stop" : view.busy ? "close" : "play") + "</span>" +
      '<span class="play-label" id="play-label">' + label + "</span>";
    el.playLabel = $("#play-label");

    if (view.running) setText(el.launchHint, t("home.hintRunning"));
    else if (view.busy) setText(el.launchHint, Math.floor(view.percent || 0) + "% · " + stageLabel(view.stage));
    else if (clientReady(view) && view.java) setText(el.launchHint, t("home.hintReady"));
    else setText(el.launchHint, t("home.hintFirst"));
  }

  function renderCards(view) {
    const status = view.clientStatus || "missing";
    const clientTone = status === "ready" ? "ok" : status === "broken" ? "bad" : "warn";
    setPill(
      el.clientState,
      status === "ready" ? t("cards.installed") : status === "broken" ? t("cards.broken") : t("cards.missing"),
      clientTone
    );
    setText(el.clientValue, view.clientVersion ? "Nebula Client " + view.clientVersion : t("cards.missing"));
    setText(el.clientSub, view.clientDetail || "");
    const canInstall = status !== "ready" || !!(view.clientUpdate && view.clientUpdate.available);
    show(el.clientAction, canInstall);
    if (canInstall) {
      setText(el.clientAction, status === "ready" ? t("cards.updateClient") : t("cards.installClient"));
      el.clientAction.disabled = !!view.busy || !!view.running;
    }

    const integrity = view.integrity || "unchecked";
    const integrityTone = integrity === "ok" ? "ok" : integrity === "mismatch" || integrity === "error" ? "bad" : "warn";
    setPill(el.integrityState, t("integrity." + integrity), integrityTone);
    setText(el.integrityValue, t("integrity." + integrity));
    setText(el.integritySub, view.integrityDetail || "");
    el.recheck.disabled = !!view.busy || !view.installed;

    setPill(el.javaState, view.java ? "Java 8" : t("cards.missing"), view.java ? "ok" : "warn");
    setText(el.javaValue, view.java ? "Java " + (view.javaVersion || "8") : t("cards.notFound"));
    setText(el.javaSub, view.java ? view.java : view.javaProblem || "");

    setPill(el.folderState, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"), view.customGameDir ? "warn" : "ok");
    setText(el.folderValue, view.gameDir || "—");
    setText(el.folderSub, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"));
  }

  // renderAccount paints the account the launcher launches as: the real
  // Minecraft name, the UUID, the face and the licence, or that nobody is
  // signed in. It never invents a player.
  function renderAccount(view) {
    const account = view.account || { signedIn: false, status: "signed-out" };
    const signedIn = !!account.signedIn;
    const name = signedIn ? account.name || "—" : t("account.none");

    if (el.sideFace) {
      if (signedIn && account.avatar) {
        el.sideFace.src = account.avatar;
        show(el.sideFace, true);
        show(el.sideAvatar, false);
      } else {
        show(el.sideFace, false);
        show(el.sideAvatar, true);
        setText(el.sideAvatar, (signedIn ? name : "N").slice(0, 1));
      }
    }

    setText(el.heroAccount, name);
    if (el.heroFace) {
      if (signedIn && account.avatar) {
        el.heroFace.src = account.avatar;
        show(el.heroFace, true);
      } else {
        show(el.heroFace, false);
      }
    }
    const waiting = view.signInState === "waiting";
    if (el.heroSignIn) {
      show(el.heroSignIn, !signedIn || waiting);
      setText(el.heroSignIn, waiting ? t("account.cancel") : t("account.signIn"));
    }
    show(el.heroSignOut, signedIn && !waiting);

    setText(el.accountName, name);
    setText(el.accountUuid, signedIn ? account.uuid || "" : "");
    show(el.accountUuid, signedIn && !!account.uuid);
    if (signedIn) {
      const licensed = !!account.entitled;
      setText(el.accountLicense, licensed ? t("account.licensed") : t("account.unlicensed"));
      el.accountLicense.classList.toggle("ok", licensed);
      el.accountLicense.classList.toggle("warn", !licensed);
    } else {
      setText(el.accountLicense, waiting ? t("account.waiting") : view.clientIdConfigured === false ? t("account.playFirst") : "");
      el.accountLicense.classList.remove("ok");
      el.accountLicense.classList.toggle("warn", !waiting);
    }
    show(el.accountSignIn, !signedIn && !waiting);
    show(el.accountSignOut, signedIn);
    show(el.accountRefresh, signedIn);

    const entries = view.accounts || [];
    if (el.accountSwitch) {
      const options = entries.map((entry) => {
        const option = document.createElement("option");
        option.value = entry.uuid;
        option.textContent = entry.name + (entry.active ? " ·" : "");
        option.selected = !!entry.active;
        return option;
      });
      el.accountSwitch.replaceChildren(...options);
      show(el.accountSwitch, entries.length > 1);
    }
  }

  async function signInOrCancel() {
    if (app.view && app.view.signInState === "waiting") {
      await call("CancelSignIn").catch(claimError);
      return;
    }
    hideBanner();
    try {
      const next = await call("SignIn");
      if (next) render(next);
    } catch (err) {
      showError({ code: "account-config", message: claimError(err) });
    }
  }

  async function signOut() {
    try {
      const next = await call("SignOut");
      if (next) render(next);
      notify("info", t("account.none"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function refreshAccount() {
    try {
      const next = await call("RefreshAccount");
      if (next) render(next);
      notify("ok", t("toasts.checked"));
    } catch (err) {
      showError({ code: "account-expired", message: claimError(err) });
    }
  }

  async function switchAccount(uuid) {
    if (!uuid) return;
    try {
      const next = await call("SwitchAccount", uuid);
      if (next) render(next);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  function renderSettings(view) {
    const memory = String(view.memoryMB || 2048);
    if (el.memory.querySelector('option[value="' + memory + '"]')) el.memory.value = memory;

    if (document.activeElement !== el.setGameDir) el.setGameDir.value = view.gameDir || "";
    setText(el.gameHint, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"));
    el.gameHint.classList.remove("warn");

    setText(el.setMc, "Minecraft " + (view.minecraftVersion || "") + " · Forge " + (view.forgeVersion || ""));

    if (document.activeElement !== el.language) el.language.value = view.language || "";
    setText(el.languageHint, t("settings.languageHint"));

    setText(el.setLauncher, "v" + (view.launcherVersion || ""));
    show(el.settingsUpdateLauncher, !!(view.launcherUpdate && view.launcherUpdate.available));
    setText(
      el.launcherHint,
      (view.launcherUpdate && view.launcherUpdate.message) || (view.launcherLatest ? "v" + view.launcherLatest : "")
    );
    el.launcherHint.classList.toggle("warn", !!(view.launcherUpdate && view.launcherUpdate.configured === false));

    setText(el.setJava, view.java ? "Java " + (view.javaVersion || "8") : t("cards.notFound"));
    setText(el.setJavaPath, view.java || "");
    show(el.setJavaProblem, !!view.javaProblem);
    setText(el.setJavaProblem, view.javaProblem || "");

    setText(el.setLogFile, view.logFile || "—");
    setText(el.setPlatform, (view.platform || "") + " · " + (view.channel || "stable"));
    setText(el.setInstallDir, view.installDir || "—");
    setText(el.setIntegrity, t("integrity." + (view.integrity || "unchecked")));
  }

  function renderAbout(view) {
    setText(el.aboutVersion, "v" + (view.launcherVersion || ""));
    setText(el.aboutClient, view.clientVersion ? "Nebula Client " + view.clientVersion : t("versions.none"));
    setText(el.aboutMc, "Minecraft " + (view.minecraftVersion || ""));
    setText(el.aboutForge, "Forge " + (view.forgeVersion || ""));
    setText(el.aboutPlatform, view.platform || "");
    setText(el.aboutInstall, view.installDir || "—");
    setText(el.aboutGame, view.gameDir || "—");
    setText(el.aboutLog, view.logFile || "—");
  }

  function versionsRow(iconName, title, sub, parts) {
    const node = document.createElement("article");
    node.className = "versions-row";

    const mark = document.createElement("span");
    mark.className = "versions-icon";
    mark.innerHTML = icon(iconName);

    const text = document.createElement("div");
    text.className = "versions-text";
    const name = document.createElement("strong");
    name.textContent = title;
    const detail = document.createElement("span");
    detail.textContent = sub;
    text.append(name, detail);

    const edge = document.createElement("div");
    edge.className = "versions-side";
    for (const part of parts) {
      const value = document.createElement("span");
      if (part.strong) {
        const strong = document.createElement("b");
        strong.textContent = part.text;
        value.append(strong);
      } else {
        value.textContent = part.text;
      }
      edge.append(value);
    }

    node.append(mark, text, edge);
    return node;
  }

  function renderVersions() {
    const view = app.view;
    if (!view || !el.versionsList) return;
    const rows = [];

    rows.push(
      versionsRow("download", t("versions.launcher"), t("versions.launcherHint"), [
        { text: t("versions.installed") },
        { text: "v" + (view.launcherVersion || ""), strong: true },
      ])
    );

    rows.push(
      versionsRow("package", t("versions.client"), view.clientDetail || t("versions.clientHint"), view.clientVersion
        ? [{ text: t("versions.installed") }, { text: view.clientVersion, strong: true }]
        : [{ text: t("versions.none") }])
    );

    rows.push(
      versionsRow("cpu", t("versions.minecraft"), t("versions.minecraftHint"), [
        { text: view.minecraftVersion || "1.8.9", strong: true },
      ])
    );

    rows.push(
      versionsRow("versions", t("versions.forge"), t("versions.forgeHint"), [
        { text: view.forgeVersion || "", strong: true },
      ])
    );

    rows.push(
      versionsRow("java", t("versions.java"), view.java || view.javaProblem || t("versions.javaHint"),
        view.javaVersion ? [{ text: view.javaVersion, strong: true }] : [{ text: t("versions.notFound") }])
    );

    el.versionsList.replaceChildren(...rows);
  }

  function releaseCard(name, info) {
    const node = document.createElement("article");
    node.className = "release";

    const head = document.createElement("div");
    head.className = "release-head";
    const label = document.createElement("span");
    label.className = "release-name";
    label.textContent = name;
    const version = document.createElement("span");
    version.className = "release-version";
    version.textContent = info.latest || info.current || "—";
    head.append(label, version);

    const side = document.createElement("div");
    side.className = "release-side";
    const bits = [];
    if (info.releasedAt) bits.push(t("news.released") + " " + String(info.releasedAt).slice(0, 10));
    if (info.channel) bits.push(t("versions.channel") + " " + info.channel);
    if (info.size) bits.push(formatBytes(info.size));
    side.textContent = bits.join(" · ");

    const notes = document.createElement("p");
    notes.className = "release-notes";
    const text = (info.notes || "").trim();
    if (info.configured === false) {
      notes.textContent = info.message || "";
    } else if (info.available) {
      notes.textContent = text || t("news.noNotes");
      notes.classList.toggle("is-empty", !text);
    } else {
      notes.textContent = text || t("news.upToDate") + (info.current ? " · " + info.current : "");
      notes.classList.toggle("is-empty", !text);
    }

    node.append(head, side, notes);
    return node;
  }

  function renderNews() {
    if (!el.newsList) return;
    const cards = [];
    if (app.info.client) cards.push(releaseCard(t("news.client"), app.info.client));
    if (app.info.launcher) cards.push(releaseCard(t("news.launcher"), app.info.launcher));
    el.newsList.replaceChildren(...cards);
    show(el.newsEmpty, cards.length === 0);
  }

  function formatBytes(bytes) {
    const value = Number(bytes);
    if (!Number.isFinite(value) || value <= 0) return "";
    const units = app.lang === "en" ? ["B", "KB", "MB", "GB"] : ["Б", "КБ", "МБ", "ГБ"];
    let size = value;
    let unit = 0;
    while (size >= 1024 && unit < units.length - 1) {
      size /= 1024;
      unit += 1;
    }
    const digits = unit === 0 || size >= 100 ? 0 : 1;
    const text = size.toFixed(digits);
    return (app.lang === "en" ? text : text.replace(".", ",")) + " " + units[unit];
  }

  function formatRate(bytesPerSecond, etaSeconds) {
    const parts = [];
    const bytes = Number(bytesPerSecond);
    if (Number.isFinite(bytes) && bytes > 0) {
      parts.push(formatBytes(bytes) + (app.lang === "en" ? "/s" : "/с"));
    }
    const eta = Number(etaSeconds);
    if (Number.isFinite(eta) && eta > 0) {
      parts.push(eta < 60 ? eta + (app.lang === "en" ? " s" : " с") : Math.round(eta / 60) + (app.lang === "en" ? " min" : " мин"));
    }
    return parts.join(" · ");
  }

  function renderProgress(payload) {
    const incoming = Number(payload && payload.percent);
    if (Number.isFinite(incoming) && incoming > app.percent) app.percent = Math.min(100, incoming);
    if (!app.percent) app.percent = 0;

    el.bar.style.width = app.percent + "%";
    setText(el.percent, Math.floor(app.percent) + "%");
    el.play.style.setProperty("--p", String(app.percent));
    setText(el.speed, formatRate(payload && payload.speedBps, payload && payload.etaSeconds));
    setText(el.progressDetail, (payload && payload.detail) || "");

    const stage = (app.view && app.view.stage) || (payload && payload.stage) || "java";
    setText(el.stage, (payload && payload.detail) || stageLabel(stage));

    const busy = !!(app.view && app.view.busy);
    show(el.progress, busy);
    if (busy) {
      if (el.playLabel) setText(el.playLabel, t("home.cancel"));
      setText(el.launchHint, Math.floor(app.percent) + "% · " + stageLabel(stage));
    }
  }

  /* -------------------------------- overlays ------------------------------ */

  function notify(tone, text) {
    if (!text || !el.toasts) return;
    const node = document.createElement("div");
    node.className = "toast";
    node.dataset.tone = tone || "info";
    node.innerHTML = icon(tone === "ok" ? "check" : tone === "bad" ? "alert" : "about");
    const label = document.createElement("span");
    label.textContent = text;
    node.append(label);
    el.toasts.append(node);
    setTimeout(() => {
      node.classList.add("is-leaving");
      setTimeout(() => node.remove(), 200);
    }, 4200);
  }

  function showBanner(options) {
    const banner = options || {};
    el.banner.classList.toggle("is-ok", banner.tone === "ok");
    setText(el.bannerTitle, banner.title || t("banner.title"));
    setText(el.bannerText, banner.text || "");
    show(el.banner, !!(banner.title || banner.text));
    show(el.bannerAction, !!banner.action);
    el.banner.dataset.action = banner.action || "";
    if (banner.action) setText(el.bannerAction, t("banner.startAnyway"));
  }

  function hideBanner() {
    show(el.banner, false);
    el.banner.dataset.action = "";
  }

  function explain(code, message) {
    const known = pick(I18N[app.lang], "errors." + code) || pick(I18N[app.lang], "errors.unknown");
    return known + (message ? " " + message : "");
  }

  let modalResolve = null;

  function confirmDialog(options) {
    setText(el.modalTitle, options.title);
    setText(el.modalText, options.text);
    setText(el.modalConfirm, options.confirm || t("common.continue"));
    show(el.modal, true);
    return new Promise((resolve) => {
      modalResolve = resolve;
    });
  }

  function closeModal(answer) {
    show(el.modal, false);
    const resolve = modalResolve;
    modalResolve = null;
    if (resolve) resolve(!!answer);
  }

  /* --------------------------------- pages -------------------------------- */

  function go(page) {
    if (!page || page === app.page) return;
    app.page = page;
    el.body.dataset.page = page;
    for (const node of $$(".page")) {
      const active = node.dataset.page === page;
      node.hidden = !active;
      node.classList.toggle("is-active", active);
    }
    for (const node of $$(".nav-item")) {
      const active = node.dataset.page === page;
      node.classList.toggle("is-active", active);
      node.setAttribute("aria-selected", active ? "true" : "false");
    }
    const content = $(".content");
    if (content) content.scrollTop = 0;
  }

  function goTab(tab) {
    if (!tab) return;
    app.tab = tab;
    for (const node of $$("[data-settings-tab]")) {
      const active = node.dataset.settingsTab === tab;
      node.classList.toggle("is-active", active);
      node.setAttribute("aria-selected", active ? "true" : "false");
    }
    for (const node of $$("[data-settings-panel]")) {
      const active = node.dataset.settingsPanel === tab;
      node.hidden = !active;
      node.classList.toggle("is-active", active);
    }
  }

  function repaint() {
    if (app.view) render(app.view);
  }

  /* -------------------------------- actions ------------------------------- */

  function claimError(err) {
    const message = err && err.message ? err.message : String(err);
    notify("bad", message);
    return message;
  }

  async function togglePlay() {
    const view = app.view || {};
    if (!view.account || !view.account.signedIn) {
      // Play without an account would be a launch as an invented player, and
      // Minecraft's servers refuse it: the sign-in is the first step.
      notify("bad", t("account.playFirst"));
      await signInOrCancel();
      return;
    }
    if (view.busy) {
      await call("Cancel").catch(claimError);
      return;
    }
    if (view.running) {
      const stop = await confirmDialog({ title: t("home.stopTitle"), text: t("home.stopText"), confirm: t("home.stop") });
      if (!stop) return;
      await call("Cancel").catch(claimError);
      notify("info", t("home.stopped"));
      return;
    }

    hideBanner();
    app.percent = 0;
    el.bar.style.width = "0%";
    setText(el.percent, "0%");
    show(el.progress, true);
    try {
      const next = await call("Start");
      if (next) render(next);
    } catch (err) {
      showError({ code: "launch", message: claimError(err) });
    }
  }

  async function installClient() {
    hideBanner();
    app.percent = 0;
    el.bar.style.width = "0%";
    show(el.progress, true);
    el.clientAction.disabled = true;
    try {
      const next = await call("InstallClient");
      if (next) render(next);
    } catch (err) {
      showError({ code: "client", message: claimError(err) });
    } finally {
      el.clientAction.disabled = false;
    }
  }

  async function updateLauncher() {
    hideBanner();
    el.settingsUpdateLauncher.disabled = true;
    try {
      const next = await call("UpdateLauncher");
      if (next) render(next);
    } catch (err) {
      showError({ code: "launcher-update", message: claimError(err) });
    } finally {
      el.settingsUpdateLauncher.disabled = false;
    }
  }

  async function checkIntegrity() {
    hideBanner();
    el.recheck.disabled = true;
    try {
      const report = await call("CheckIntegrity");
      notify(report && report.status === "ok" ? "ok" : "bad", t("integrity." + ((report && report.status) || "unchecked")));
      const view = await call("Bootstrap").catch(() => null);
      if (view) render(view);
    } catch (err) {
      showError({ code: "integrity", message: claimError(err) });
    } finally {
      el.recheck.disabled = false;
    }
  }

  async function checkLauncher() {
    el.settingsCheckLauncher.disabled = true;
    try {
      const info = await call("CheckLauncherUpdates");
      if (info) {
        app.info.launcher = info;
        app.checked = true;
        repaint();
      }
    } catch (err) {
      notify("bad", claimError(err));
    } finally {
      el.settingsCheckLauncher.disabled = false;
    }
  }

  async function refreshJava() {
    try {
      const view = await call("Refresh");
      if (view) render(view);
      notify("ok", t("toasts.checked"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function setMemory(value) {
    try {
      const next = await call("SetMemory", Number(value));
      if (next) render(next);
      notify("ok", t("toasts.saved"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function applyGameDir(value) {
    try {
      const next = await call("SetGameDir", (value || "").trim());
      el.setGameDir.classList.remove("is-invalid");
      if (next) render(next);
      notify("ok", t("toasts.saved"));
    } catch (err) {
      el.setGameDir.classList.add("is-invalid");
      setText(el.gameHint, err && err.message ? err.message : String(err));
      el.gameHint.classList.add("warn");
    }
  }

  async function pickGameDir() {
    try {
      const dir = await call("PickGameDir");
      if (dir) el.setGameDir.value = dir;
    } catch (err) {
      setText(el.gameHint, claimError(err));
      el.gameHint.classList.add("warn");
    }
  }

  async function setLanguage(value) {
    // "Auto" is the empty code: the window follows the system's language
    // again, which is what the launcher ships before the player chooses.
    app.langChosen = !!value;
    try {
      const next = await call("SetLanguage", value || "");
      if (!next) return;
      render(next);
      notify("ok", t("toasts.saved"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function openFolder(which) {
    try {
      await call("OpenFolder", which);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function refresh() {
    try {
      const view = await call("Refresh");
      if (view) render(view);
      notify("ok", t("toasts.checked"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function loadNews() {
    el.newsRefresh.disabled = true;
    try {
      const client = await call("CheckClientUpdates").catch((err) => {
        notify("bad", claimError(err));
        return null;
      });
      const launcher = await call("CheckLauncherUpdates").catch((err) => {
        notify("bad", claimError(err));
        return null;
      });
      if (client) app.info.client = client;
      if (launcher) app.info.launcher = launcher;
      app.checked = !!(client || launcher);
      repaint();
    } finally {
      el.newsRefresh.disabled = false;
    }
  }

  function showError(payload) {
    const code = (payload && payload.code) || "unknown";
    show(el.progress, false);
    app.percent = 0;
    el.bar.style.width = "0%";
    setText(el.speed, "");
    setText(el.percent, "0%");
    showBanner({
      tone: "bad",
      title: t("banner.title"),
      text: explain(code, payload && payload.message),
      action: code === "integrity" ? "integrity" : "",
    });
    if (app.view) {
      app.view.busy = false;
      render(app.view);
    }
  }

  function showExit(payload) {
    show(el.progress, false);
    app.percent = 0;
    el.bar.style.width = "0%";
    setText(el.speed, "");
    const code = payload && typeof payload.code === "number" ? payload.code : 0;
    notify(code === 0 ? "ok" : "bad", code === 0 ? t("toasts.exited") : t("toasts.exited") + " (" + code + ")");
  }


  /* --------------------------------- wiring ------------------------------- */

  function wire() {
    for (const node of $$(".nav-item")) {
      node.addEventListener("click", () => go(node.dataset.page));
    }
    for (const node of $$("[data-go]")) {
      node.addEventListener("click", () => {
        go(node.dataset.go);
        if (node.dataset.settingsTabTarget) goTab(node.dataset.settingsTabTarget);
      });
    }
    for (const node of $$("[data-settings-tab]")) {
      node.addEventListener("click", () => goTab(node.dataset.settingsTab));
    }

    el.play.addEventListener("click", togglePlay);
    el.cancel.addEventListener("click", () => call("Cancel").catch(claimError));
    el.homeRefresh.addEventListener("click", refresh);
    el.newsRefresh.addEventListener("click", loadNews);
    el.versionsRefresh.addEventListener("click", refresh);
    el.clientAction.addEventListener("click", installClient);
    el.recheck.addEventListener("click", checkIntegrity);
    el.settingsCheckClient.addEventListener("click", checkIntegrity);
    el.settingsRecheck.addEventListener("click", checkIntegrity);
    el.settingsCheckLauncher.addEventListener("click", checkLauncher);
    el.settingsUpdateLauncher.addEventListener("click", updateLauncher);
    el.settingsRefreshJava.addEventListener("click", refreshJava);
    el.settingsBrowse.addEventListener("click", pickGameDir);
    el.settingsOpenGame.addEventListener("click", () => openFolder("game"));
    el.settingsOpenLogs.addEventListener("click", () => openFolder("logs"));
    el.settingsOpenInstall.addEventListener("click", () => openFolder("install"));

    const aboutInstall = $("#about-open-install");
    const aboutGame = $("#about-open-game");
    const aboutLogs = $("#about-open-logs");
    if (aboutInstall) aboutInstall.addEventListener("click", () => openFolder("install"));
    if (aboutGame) aboutGame.addEventListener("click", () => openFolder("game"));
    if (aboutLogs) aboutLogs.addEventListener("click", () => openFolder("logs"));

    el.bannerClose.addEventListener("click", hideBanner);
    el.bannerAction.addEventListener("click", () => {
      const action = el.banner.dataset.action;
      hideBanner();
      if (action === "integrity") {
        call("ForceStart")
          .then((next) => next && render(next))
          .catch((err) => showError({ code: "launch", message: claimError(err) }));
        return;
      }
      if (action) installClient();
    });

    el.modalCancel.addEventListener("click", () => closeModal(false));
    el.modalConfirm.addEventListener("click", () => closeModal(true));
    el.modal.addEventListener("click", (event) => {
      if (event.target === el.modal) closeModal(false);
    });
    document.addEventListener("keydown", (event) => {
      if (event.key === "Escape" && !el.modal.hidden) closeModal(false);
    });

    el.heroSignIn.addEventListener("click", signInOrCancel);
    el.heroSignOut.addEventListener("click", signOut);
    el.accountSignIn.addEventListener("click", signInOrCancel);
    el.accountSignOut.addEventListener("click", signOut);
    el.accountRefresh.addEventListener("click", refreshAccount);
    el.accountSwitch.addEventListener("change", () => switchAccount(el.accountSwitch.value));
    el.memory.addEventListener("change", () => setMemory(el.memory.value));
    el.language.addEventListener("change", () => setLanguage(el.language.value));
    el.setGameDir.addEventListener("change", () => applyGameDir(el.setGameDir.value));

    el.minimise.addEventListener("click", () => call("Minimise").catch(() => {}));
    el.maximise.addEventListener("click", () => call("ToggleMaximise").catch(() => {}));
    el.close.addEventListener("click", () => call("QuitApp").catch(() => {}));
  }

  function subscribe() {
    if (!eventsApi || !eventsApi.EventsOn) return;
    eventsApi.EventsOn("launcher:state", (next) => {
      if (next) render(next);
    });
    eventsApi.EventsOn("launcher:progress", (payload) => {
      if (!payload) return;
      if (app.view && payload.stage) app.view.stage = payload.stage;
      renderProgress(payload);
    });
    eventsApi.EventsOn("launcher:error", showError);
    eventsApi.EventsOn("launcher:exit", showExit);
    eventsApi.EventsOn("launcher:update", (payload) => {
      notify("ok", t("toasts.updated"));
      if (payload && payload.version) {
        showBanner({ tone: "ok", title: t("toasts.updated"), text: "Nebula Launcher " + payload.version, action: "" });
      }
    });
  }

  /* ------------------------------ design mock ----------------------------- */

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
      language: "",
      minecraftVersion: "1.8.9",
      forgeVersion: "11.15.1.2318",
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
      speedBps: 0,
      etaSeconds: 0,
      logFile: "C:\\Users\\you\\AppData\\Local\\Nebula\\Client\\logs\\launcher.log",
      platform: "windows/amd64",
      skipIntegrity: false,
    },
    timer: null,
  };

  const mockListeners = {};
  const emitMock = (name, payload) => (mockListeners[name] || []).forEach((fn) => fn(payload));

  function mockInfo(component, version, notes) {
    return {
      component,
      configured: true,
      available: component === "client",
      current: "1.0.0",
      latest: version,
      channel: "stable",
      notes,
      releasedAt: "2026-11-21T12:00:00Z",
      size: 268435456,
      message: component === "client" ? "version " + version + " is available" : "up to date",
    };
  }

  function mockCall(method, ...args) {
    switch (method) {
      case "Bootstrap":
        return Promise.resolve(mock.view);
      case "Refresh":
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "CheckIntegrity":
        mock.view.integrity = "ok";
        mock.view.integrityDetail = "all 1 files match";
        emitMock("launcher:state", mock.view);
        return Promise.resolve({ status: "ok", detail: "all 1 files match" });
      case "SetUsername":
        mock.view.username = args[0];
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetMemory":
        mock.view.memoryMB = args[0];
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetGameDir":
        mock.view.gameDir = args[0];
        mock.view.customGameDir = !!args[0];
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetLanguage":
        mock.view.language = args[0] || "";
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "PickGameDir":
        return Promise.resolve(mock.view.gameDir);
      case "CheckClientUpdates":
        return Promise.resolve(
          mockInfo(
            "client",
            "1.0.1",
            "Три новые настройки HUD, быстрее отрисовка прицела.\nИсправлено сохранение профилей."
          )
        );
      case "CheckLauncherUpdates":
        return Promise.resolve(mockInfo("launcher", "1.0.0", "Первый публичный выпуск лаунчера."));
      case "OpenFolder":
      case "Minimise":
      case "ToggleMaximise":
      case "QuitApp":
        return Promise.resolve(null);
      case "Cancel":
        clearInterval(mock.timer);
        mock.timer = null;
        mock.view.busy = false;
        mock.view.running = false;
        mock.view.percent = 0;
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
    mock.view.busy = true;
    mock.view.running = false;
    emitMock("launcher:state", mock.view);
    const ladder = [
      { until: 20, stage: "java", detail: "looking for Java 8", bytes: 60 << 20 },
      { until: 42, stage: "client", detail: "downloading client 1.0.0", bytes: 4 << 20 },
      { until: 48, stage: "integrity", detail: "verifying the client", bytes: 0 },
      { until: 94, stage: "prepare", detail: "libraries", bytes: 120 << 20 },
      { until: 100, stage: "launch", detail: "starting Minecraft", bytes: 0 },
    ];
    mock.timer = setInterval(() => {
      percent = Math.min(100, percent + Math.random() * 9 + 3);
      const rung = ladder.find((item) => percent <= item.until) || ladder[ladder.length - 1];
      const speed = rung.bytes ? 6.4 * 1024 * 1024 : 0;
      mock.view.stage = rung.stage;
      mock.view.percent = percent;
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
        emitMock("launcher:state", mock.view);
      }
    }, 150);
    return Promise.resolve(mock.view);
  }

  /* ---------------------------------- boot -------------------------------- */

  async function boot() {
    applyLanguage();
    wire();
    goTab(app.tab);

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
      showError({ code: "launch", message: err && err.message ? err.message : String(err) });
    }
  }

  boot();
})();
