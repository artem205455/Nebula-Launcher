/* Nebula Launcher UI.
 *
 * One window, seven pages, one state object. Everything on screen comes from
 * the Go side (window.go.main.App.*) and from its events:
 *
 *   launcher:state     the whole State object, after anything changed
 *   launcher:progress  one progress snapshot of the one-click play
 *   launcher:error     a run failed, with a code the UI explains
 *   launcher:exit      Minecraft exited, with its exit code
 *   launcher:update    a launcher update was applied
 *   launcher:skins     the Nebula Skins connection, its skin and its history
 *
 * Nothing is invented here. Every control calls a bound method, and a control
 * whose feature is not in the backend is not in the window.
 */

(() => {
  "use strict";

  /* --------------------------------- i18n --------------------------------- */

  const I18N = {
    ru: {
      nav: { label: "Разделы", home: "Главная", news: "Новости", versions: "Версии", servers: "Серверы", skins: "Скины", settings: "Настройки", about: "О лаунчере" },
      window: { minimise: "Свернуть", maximise: "Развернуть", close: "Закрыть" },
      common: { cancel: "Отмена", continue: "Продолжить", apply: "Применить", dismiss: "Скрыть" },
      top: { notifications: "Уведомления", noNotifications: "Пока нечего показать" },
      side: { note: "Minecraft 1.8.9 · Forge 11.15.1.2318", ready: "Готов к запуску", setup: "Требуется установка", running: "Игра запущена", busy: "Идёт подготовка" },
      home: {
        eyebrow: "Лаунчер Nebula",
        title: "С возвращением, ",
        refresh: "Обновить",
        whatsNew: "Что нового",
        version: "Версия Minecraft",
        mode: "Режим установки",
        modeDetail: "Что будет установлено",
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
        lastLaunch: "Последний запуск",
        lastAt: "Когда",
        lastMode: "Режим",
        lastClient: "Клиент",
        lastExit: "Завершение",
        lastUptime: "Длительность",
        exitClean: "закрыта штатно",
        exitCode: "код",
        notYet: "ещё не запускалась",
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
      stage: { java: "Java 8", client: "Клиент", integrity: "Целостность", prepare: "Minecraft 1.8.9", launch: "Запуск", optifine: "OptiFine", check: "Проверка" },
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
        sub: "Профиль, который ставит лаунчер, и что уже на диске",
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
        install: "Установить профиль",
        installClient: "Установить клиент",
        check: "Проверить файлы",
        remove: "Удалить профиль",
        optifinePage: "Официальная страница",
        optifineFile: "Выбрать файл",
        ready: "Готов",
        notReady: "Не установлен",
        removeTitle: "Удалить профиль?",
        removeText: "Удаляется только папка версии, которую пишет лаунчер. Миры, моды, скриншоты и настройки остаются на месте.",
        empty: "По этому запросу ничего не найдено",
        prepared: "Профиль подготовлен",
        removed: "Профиль удалён",
      },
      servers: {
        eyebrow: "Избранное",
        title: "Серверы",
        sub: "Список избранных серверов и их ответ на запрос статуса",
        refresh: "Проверить все",
        add: "Добавить сервер",
        addHint: "Адрес вида play.example.com или play.example.com:25565",
        addButton: "Добавить",
        empty: "В избранном пока нет серверов",
        online: "Онлайн",
        offline: "Нет ответа",
        unchecked: "Не проверялся",
        players: "Игроки",
        latency: "Отклик",
        version: "Версия",
        remove: "Убрать",
        removed: "Сервер убран из избранного",
        added: "Сервер добавлен",
        checked: "Проверка завершена",
        unknown: "Сервер не ответил: онлайн и число игроков неизвестны",
      },
      skins: {
        eyebrow: "Nebula Skins",
        title: "Скины",
        sub: "Свой сервис скинов: отдельная сессия, не аккаунт Microsoft",
        refresh: "Обновить",
        connection: "Подключение",
        stateMissing: "Сервис не настроен",
        stateIdle: "Не подключено",
        stateWaiting: "Ожидание подтверждения",
        stateUploading: "Отправка скина",
        stateRemoving: "Удаление скина",
        stateLinked: "Подключено",
        stateError: "Не удалось подключиться",
        connect: "Подключить",
        cancel: "Отменить",
        disconnect: "Отключить",
        missingHint: "В этой сборке нет адреса Nebula Skins",
        idleHint: "Подключите Nebula Skins, чтобы ставить свои скины",
        signInHint: "Сначала войдите через Microsoft: подключается ваш Minecraft-аккаунт",
        waitingHint: "Откройте сайт Nebula Skins, введите код и подтвердите подключение",
        linkedHint: "Скин хранится в Nebula Skins, а не в Minecraft",
        code: "Код",
        address: "Адрес",
        previewTitle: "Предпросмотр",
        previewHint: "Потяните мышью, чтобы повернуть модель",
        previewEmpty: "Скин не установлен: показан макет модели",
        previewFailed: "Текстуру не удалось прочитать",
        classic: "Classic",
        slim: "Slim",
        model: "Модель",
        texture: "Текстура",
        fileHint: "PNG 64×64 или 64×32, до 64 КБ",
        choose: "Выбрать PNG",
        upload: "Установить скин",
        remove: "Удалить скин",
        removeTitle: "Удалить скин?",
        removeText: "Текущий скин исчезнет, но останется в истории.",
        noFile: "Файл не выбран",
        fileNotPng: "Это не PNG",
        fileTooLarge: "PNG больше 64 КБ",
        fileBadSize: "Нужен PNG 64×64 или 64×32",
        history: "История",
        historyHint: "Последние 20 скинов",
        historyEmpty: "Пока нет ни одного скина",
        current: "текущий",
        refreshed: "Данные Nebula Skins обновлены",
        disconnected: "Nebula Skins отключён",
      },
      settings: {
        eyebrow: "Лаунчер",
        title: "Настройки",
        sub: "Изменения применяются сразу и переживают перезапуск",
        catMinecraft: "Minecraft",
        catPerformance: "Производительность",
        catLaunch: "Запуск",
        catInterface: "Интерфейс",
        catAccount: "Аккаунт",
        catLauncher: "Лаунчер",
        advanced: "Дополнительно",
        account: "Аккаунт",
        accountHint: "Вход через Microsoft подтверждает Minecraft Java Edition",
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
        animations: "Анимации",
        animationsHint: "Плавные переходы интерфейса; отключите на слабой машине",
        animationsOn: "Включены",
        animationsOff: "Выключены",
        window: "Окно игры",
        windowHint: "Размер окна Minecraft: --width и --height",
        windowSaved: "Размер сохранён",
        jvm: "Аргументы JVM",
        jvmHint: "Передаются JVM после аргументов лаунчера; кавычки не поддерживаются",
        jvmSaved: "Аргументы сохранены",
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
      optifine: {
        installed: "Установлен",
        missing: "Не установлен",
        notRequired: "Не нужен",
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
        license: "Nebula Source-Available License",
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
        switch: "Другой аккаунт",
      },
      banner: { title: "Не удалось запустить", startAnyway: "Запустить всё равно" },
      errors: {
        client: "Не удалось установить клиент. Проверьте интернет и повторите.",
        "not-installed": "Клиент не установлен в этой игровой папке.",
        integrity: "Файлы клиента изменились. Нажмите «Обновить клиент» или запустите игру всё равно.",
        java: "Не удалось подготовить Java 8. Проверьте подключение к интернету.",
        prepare: "Не удалось подготовить файлы Minecraft. Проверьте подключение и свободное место.",
        launch: "Minecraft не запустился.",
        optifine: "OptiFine для этой сборки не установлен: откройте официальную страницу, скачайте файл и выберите его на странице «Версии».",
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
      notif: {
        clientUpdate: "Доступен клиент ",
        launcherUpdate: "Доступен лаунчер ",
        java: "Java 8 не найдена — она скачается при первом запуске",
        integrity: "Файлы клиента отличаются от контрольных сумм",
        optifine: "OptiFine не установлен, а режим его требует",
        skins: "Nebula Skins: ",
        signIn: "Вход через Microsoft не выполнен",
        ready: "Всё готово к запуску",
      },
    },
    en: {
      nav: { label: "Sections", home: "Home", news: "News", versions: "Versions", servers: "Servers", skins: "Skins", settings: "Settings", about: "About" },
      window: { minimise: "Minimise", maximise: "Maximise", close: "Close" },
      common: { cancel: "Cancel", continue: "Continue", apply: "Apply", dismiss: "Dismiss" },
      top: { notifications: "Notifications", noNotifications: "Nothing to show yet" },
      side: { note: "Minecraft 1.8.9 · Forge 11.15.1.2318", ready: "Ready to play", setup: "Setup required", running: "Game running", busy: "Preparing" },
      home: {
        eyebrow: "Nebula Launcher",
        title: "Welcome back, ",
        refresh: "Refresh",
        whatsNew: "What's new",
        version: "Minecraft version",
        mode: "Installation",
        modeDetail: "What will be installed",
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
        lastLaunch: "Last launch",
        lastAt: "When",
        lastMode: "Installation",
        lastClient: "Client",
        lastExit: "How it ended",
        lastUptime: "How long",
        exitClean: "closed cleanly",
        exitCode: "code",
        notYet: "not started yet",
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
      stage: { java: "Java 8", client: "Client", integrity: "Integrity", prepare: "Minecraft 1.8.9", launch: "Launch", optifine: "OptiFine", check: "Checking" },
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
        sub: "The profile the launcher prepares, and what is on disk",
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
        install: "Install the profile",
        installClient: "Install the client",
        check: "Check files",
        remove: "Remove the profile",
        optifinePage: "Official page",
        optifineFile: "Choose the file",
        ready: "Ready",
        notReady: "Not installed",
        removeTitle: "Remove the profile?",
        removeText: "Only the version folder the launcher writes is removed. Worlds, mods, screenshots and settings stay where they are.",
        empty: "Nothing matches this search",
        prepared: "The profile is prepared",
        removed: "The profile was removed",
      },
      servers: {
        eyebrow: "Favourites",
        title: "Servers",
        sub: "The favourite servers and how each one answered its status query",
        refresh: "Check them all",
        add: "Add a server",
        addHint: "An address such as play.example.com or play.example.com:25565",
        addButton: "Add",
        empty: "No server is in the favourites yet",
        online: "Online",
        offline: "No answer",
        unchecked: "Not checked",
        players: "Players",
        latency: "Latency",
        version: "Version",
        remove: "Remove",
        removed: "The server was removed",
        added: "The server was added",
        checked: "The check finished",
        unknown: "The server did not answer: its state and player count are unknown",
      },
      skins: {
        eyebrow: "Nebula Skins",
        title: "Skins",
        sub: "The launcher's own skin service: a separate session, not the Microsoft account",
        refresh: "Refresh",
        connection: "Connection",
        stateMissing: "Service not configured",
        stateIdle: "Not connected",
        stateWaiting: "Waiting for the site",
        stateUploading: "Sending the skin",
        stateRemoving: "Removing the skin",
        stateLinked: "Connected",
        stateError: "The connection failed",
        connect: "Connect",
        cancel: "Cancel",
        disconnect: "Disconnect",
        missingHint: "This build has no Nebula Skins address",
        idleHint: "Connect Nebula Skins to set your own skins",
        signInHint: "Sign in with Microsoft first: the account that is linked is your Minecraft one",
        waitingHint: "Open the Nebula Skins site, type the code and confirm the connection",
        linkedHint: "The skin lives in Nebula Skins, not in Minecraft",
        code: "Code",
        address: "Address",
        previewTitle: "Preview",
        previewHint: "Drag the pointer to turn the model",
        previewEmpty: "No skin is set: the model's layout is shown",
        previewFailed: "The texture could not be read",
        classic: "Classic",
        slim: "Slim",
        model: "Model",
        texture: "Texture",
        fileHint: "A PNG of 64×64 or 64×32, up to 64 KB",
        choose: "Choose a PNG",
        upload: "Set the skin",
        remove: "Delete the skin",
        removeTitle: "Delete the skin?",
        removeText: "The current skin disappears, and it stays in the history.",
        noFile: "No file is chosen",
        fileNotPng: "That is not a PNG",
        fileTooLarge: "The PNG is larger than 64 KB",
        fileBadSize: "A PNG of 64×64 or 64×32 is needed",
        history: "History",
        historyHint: "The last 20 skins",
        historyEmpty: "There is no skin yet",
        current: "current",
        refreshed: "Nebula Skins was refreshed",
        disconnected: "Nebula Skins was disconnected",
      },
      settings: {
        eyebrow: "Launcher",
        title: "Settings",
        sub: "Changes apply at once and survive a restart",
        catMinecraft: "Minecraft",
        catPerformance: "Performance",
        catLaunch: "Launch",
        catInterface: "Interface",
        catAccount: "Account",
        catLauncher: "Launcher",
        advanced: "Advanced",
        account: "Account",
        accountHint: "The Microsoft sign-in is what proves Minecraft Java Edition",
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
        animations: "Animations",
        animationsHint: "The interface's transitions; turn them off on a slow machine",
        animationsOn: "On",
        animationsOff: "Off",
        window: "Game window",
        windowHint: "The Minecraft window's size: --width and --height",
        windowSaved: "The size was saved",
        jvm: "JVM arguments",
        jvmHint: "Handed to the JVM after the launcher's own switches; quotes are not supported",
        jvmSaved: "The arguments were saved",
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
      optifine: {
        installed: "Installed",
        missing: "Not installed",
        notRequired: "Not needed",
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
        license: "Nebula Source-Available License",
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
        switch: "Another account",
      },
      banner: { title: "The launch failed", startAnyway: "Start anyway" },
      errors: {
        client: "The client could not be installed. Check the connection and try again.",
        "not-installed": "The client is not installed in this game folder.",
        integrity: "The client files changed. Press Update client, or start anyway.",
        java: "A Java 8 runtime could not be prepared. Check the connection.",
        prepare: "Minecraft files could not be prepared. Check the connection and free space.",
        launch: "Minecraft did not start.",
        optifine: "OptiFine is not installed for this build: open the official page, download the file and choose it on the Versions page.",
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
      notif: {
        clientUpdate: "Client ",
        launcherUpdate: "Launcher ",
        java: "Java 8 was not found — it is downloaded at the first launch",
        integrity: "The client files differ from their checksums",
        optifine: "OptiFine is not installed and the installation needs it",
        skins: "Nebula Skins: ",
        signIn: "The Microsoft sign-in is not done",
        ready: "Everything is ready to play",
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
    sideFace: $("#side-face"),
    sideUsername: $("#side-username"),
    sideStatus: $("#side-status"),
    sideStatusDot: $("#side-status-dot"),
    sideNote: $("#side-note"),
    sideNews: $("#side-news"),
    sideAbout: $("#side-about"),

    notifButton: $("#notif-button"),
    notifBadge: $("#notif-badge"),
    notifMenu: $("#notif-menu"),
    notifList: $("#notif-list"),
    notifEmpty: $("#notif-empty"),

    topAccount: $("#top-account"),
    topFace: $("#top-account-face"),
    topLetter: $("#top-account-letter"),
    topName: $("#top-account-name"),
    accountMenu: $("#account-menu"),
    accountMenuList: $("#account-menu-list"),
    menuSignIn: $("#menu-signin"),
    menuRefresh: $("#menu-refresh"),
    menuSignOut: $("#menu-signout"),
    menuSettings: $("#menu-settings"),
    menuAbout: $("#menu-about"),

    homeHello: $("#home-hello"),
    homeSub: $("#home-sub"),
    homeRefresh: $("#home-refresh"),
    homeNews: $("#home-news"),
    homeSettings: $("#home-settings"),
    heroClient: $("#hero-client"),
    heroLine: $("#hero-line"),
    heroStatus: $("#hero-status"),
    heroDot: $("#hero-dot"),
    heroTagMc: $("#hero-tag-mc"),
    heroTagForge: $("#hero-tag-forge"),
    heroTagMode: $("#hero-tag-mode"),
    heroTagJava: $("#hero-tag-java"),
    play: $("#play"),
    playLabel: $("#play-label"),
    launchHint: $("#launch-hint"),
    homeVersion: $("#home-version"),
    homeMode: $("#home-mode"),
    homeModeLabel: $("#home-mode-label"),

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

    lastLaunch: $("#last-launch"),
    lastLaunchAt: $("#last-launch-at"),
    lastLaunchMode: $("#last-launch-mode"),
    lastLaunchClient: $("#last-launch-client"),
    lastLaunchExit: $("#last-launch-exit"),
    lastLaunchUptime: $("#last-launch-uptime"),

    versionsRefresh: $("#versions-refresh"),
    versionsSearch: $("#versions-search"),
    versionsSort: $("#versions-sort"),
    versionsList: $("#versions-list"),
    versionsEmpty: $("#versions-empty"),
    profileName: $("#profile-name"),
    settingsProfile: $("#settings-profile"),
    profileState: $("#profile-state"),
    profileDir: $("#profile-dir"),
    profileMode: $("#profile-mode"),
    profileInstall: $("#profile-install"),
    profileClient: $("#profile-client"),
    profileCheck: $("#profile-check"),
    profileRemove: $("#profile-remove"),
    optifineState: $("#optifine-state"),
    optifineDetail: $("#optifine-detail"),
    optifinePage: $("#optifine-page"),
    optifineFile: $("#optifine-file"),

    serversRefresh: $("#servers-refresh"),
    serverName: $("#server-name"),
    serverAddress: $("#server-address"),
    serverAdd: $("#server-add"),
    serversHint: $("#servers-hint"),
    serversList: $("#servers-list"),
    serversEmpty: $("#servers-empty"),

    skinsState: $("#skins-state"),
    skinsName: $("#skins-name"),
    skinsUuid: $("#skins-uuid"),
    skinsHint: $("#skins-hint"),
    skinsCodeRow: $("#skins-code-row"),
    skinsCode: $("#skins-code"),
    skinsAddress: $("#skins-address"),
    skinsConnect: $("#skins-connect"),
    skinsCancel: $("#skins-cancel"),
    skinsDisconnect: $("#skins-disconnect"),
    skinsRefresh: $("#skins-refresh"),
    skinsCanvas: $("#skins-canvas"),
    skinsPreviewHint: $("#skins-preview-hint"),
    skinsModelState: $("#skins-model-state"),
    skinsModel: $("#skins-model"),
    skinsChoose: $("#skins-choose"),
    skinsUpload: $("#skins-upload"),
    skinsDelete: $("#skins-delete"),
    skinsFile: $("#skins-file"),
    skinsFileHint: $("#skins-file-hint"),
    skinsHistoryList: $("#skins-history-list"),
    skinsHistoryEmpty: $("#skins-history-empty"),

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
    setJava: $("#set-java"),
    setJavaPath: $("#set-java-path"),
    setJavaProblem: $("#set-java-problem"),
    settingsRefreshJava: $("#settings-refresh-java"),
    setMc: $("#set-mc"),
    settingsCheckClient: $("#settings-check-client"),
    setWindowW: $("#set-window-w"),
    setWindowH: $("#set-window-h"),
    settingsApplyWindow: $("#settings-apply-window"),
    windowHint: $("#window-hint"),
    setJvm: $("#set-jvm"),
    settingsApplyJvm: $("#settings-apply-jvm"),
    jvmHint: $("#jvm-hint"),
    language: $("#language"),
    languageHint: $("#language-hint"),
    animations: $("#animations"),
    animationsHint: $("#animations-hint"),
    setLauncher: $("#set-launcher"),
    settingsCheckLauncher: $("#settings-check-launcher"),
    settingsUpdateLauncher: $("#settings-update-launcher"),
    launcherHint: $("#launcher-hint"),
    setLogFile: $("#set-log-file"),
    settingsOpenLogs: $("#settings-open-logs"),
    setPlatform: $("#set-platform"),
    setInstallDir: $("#set-install-dir"),
    setIntegrity: $("#set-integrity"),
    settingsOpenInstall: $("#settings-open-install"),
    settingsRecheck: $("#settings-recheck"),
    settingsAbout: $("#settings-about"),

    newsList: $("#news-list"),
    newsEmpty: $("#news-empty"),
    newsRefresh: $("#news-refresh"),

    aboutVersion: $("#about-version"),
    aboutClient: $("#about-client"),
    aboutMc: $("#about-mc"),
    aboutForge: $("#about-forge"),
    aboutPlatform: $("#about-platform"),
    aboutInstall: $("#about-install"),
    aboutGame: $("#about-game"),
    aboutLog: $("#about-log"),
    aboutOpenInstall: $("#about-open-install"),
    aboutOpenGame: $("#about-open-game"),
    aboutOpenLogs: $("#about-open-logs"),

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
    // The model the Skins page uploads with, whether the player chose it,
    // and the file they picked and have not sent yet.
    skinsModel: "classic",
    skinsModelChosen: false,
    skinsFile: null,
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
    node.classList.remove("is-ok", "is-warn", "is-bad", "is-busy");
    if (tone) node.classList.add("is-" + tone);
  }

  function show(node, visible) {
    if (node) node.hidden = !visible;
  }

  function setPlayIcon(name) {
    const use = el.play && el.play.querySelector("use");
    if (use) use.setAttribute("href", "#i-" + name);
  }

  /* ------------------------------- rendering ------------------------------ */

  function integrityLabel(view) {
    return t("integrity." + (view.integrity || "unchecked"));
  }

  function clientReady(view) {
    return !!view && view.clientStatus === "ready";
  }

  function signedIn(view) {
    return !!(view && view.account && view.account.signedIn);
  }

  function isOptiFine(view) {
    return !!view && view.mode === "forge-optifine";
  }

  function modeLabel(mode) {
    return mode === "forge-optifine" ? "Forge + OptiFine" : "Forge";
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
    setText(el.sideStatus, state.text);
    if (el.sideStatusDot) el.sideStatusDot.dataset.tone = state.tone;
    el.body.dataset.state = view.running ? "running" : view.busy ? "busy" : "idle";
    el.body.dataset.motion = view.animations === false ? "off" : "on";
    setText(el.sideNote, "Minecraft " + (view.minecraftVersion || "1.8.9") + " · Forge " + (view.forgeVersion || "11.15.1.2318"));

    renderTopbar(view);
    renderHero(view, state);
    renderLaunchBar(view);
    renderCards(view);
    renderLastLaunch(view);
    renderAccount(view);
    renderSkins(view);
    renderProfile(view);
    renderVersions();
    renderServers(view);
    renderSettings(view);
    renderAbout(view);
    renderNews();
    renderNotifications(view);
    renderProgress({ percent: view.percent || 0, speedBps: view.speedBps, etaSeconds: view.etaSeconds });
  }

  function renderTopbar(view) {
    const signed = signedIn(view);
    const account = view.account || {};
    const name = signed ? account.name || "—" : t("account.none");
    setText(el.topName, name);
    if (signed && account.avatar) {
      el.topFace.src = account.avatar;
      show(el.topFace, true);
      show(el.topLetter, false);
    } else {
      show(el.topFace, false);
      show(el.topLetter, true);
      setText(el.topLetter, (signed ? name : "N").slice(0, 1));
    }
    show(el.menuSignOut, signed);
    show(el.menuRefresh, signed);
    setText(el.menuSignIn, view.signInState === "waiting" ? t("account.cancel") : t("account.signIn"));

    const entries = view.accounts || [];
    const items = entries.map((entry) => {
      const node = document.createElement("button");
      node.type = "button";
      node.className = "menu-item" + (entry.active ? " is-active" : "");
      node.dataset.account = entry.uuid;
      node.innerHTML = icon("user");
      const label = document.createElement("span");
      label.textContent = entry.name + (entry.active ? " ·" : "");
      node.append(label);
      node.disabled = !!entry.active;
      return node;
    });
    if (el.accountMenuList) el.accountMenuList.replaceChildren(...items);
  }

  // renderNotifications turns the state into the short list behind the bell.
  // Every line is a fact the launcher already holds; nothing is invented for
  // the badge.
  function notifications(view) {
    const items = [];
    if (!signedIn(view)) items.push({ tone: "warn", icon: "user", text: t("notif.signIn") });
    if (view.clientUpdate && view.clientUpdate.available) {
      items.push({ tone: "warn", icon: "package", text: t("notif.clientUpdate") + view.clientUpdate.latest });
    }
    if (view.launcherUpdate && view.launcherUpdate.available) {
      items.push({ tone: "warn", icon: "download", text: t("notif.launcherUpdate") + view.launcherUpdate.latest });
    }
    if (!view.java) items.push({ tone: "warn", icon: "java", text: t("notif.java") });
    if (view.integrity === "mismatch") items.push({ tone: "bad", icon: "shield", text: t("notif.integrity") });
    if (isOptiFine(view) && view.optifine && !view.optifine.installed) {
      items.push({ tone: "warn", icon: "rocket", text: t("notif.optifine") });
    }
    const skins = view.skins || {};
    if (skins.status === "error" && skins.detail) {
      items.push({ tone: "bad", icon: "skins", text: t("notif.skins") + skins.detail });
    }
    if (!items.length && clientReady(view) && view.java) {
      items.push({ tone: "ok", icon: "check", text: t("notif.ready") });
    }
    return items;
  }

  function renderNotifications(view) {
    const items = notifications(view);
    if (!el.notifList) return;
    el.notifList.replaceChildren(
      ...items.map((item) => {
        const node = document.createElement("div");
        node.className = "menu-notice";
        node.dataset.tone = item.tone;
        node.innerHTML = icon(item.icon);
        const text = document.createElement("span");
        text.textContent = item.text;
        node.append(text);
        return node;
      })
    );
    show(el.notifEmpty, items.length === 0);
    setText(el.notifBadge, String(items.filter((item) => item.tone !== "ok").length));
    show(el.notifBadge, items.some((item) => item.tone !== "ok"));
  }

  function renderHero(view, state) {
    setText(el.homeHello, view.username || "Player");
    const channel = view.channel || "stable";
    if (clientReady(view)) {
      setText(el.homeSub, "Nebula Client " + (view.clientVersion || "") + " · " + modeLabel(view.mode) + " · " + channel);
    } else {
      setText(el.homeSub, t("cards.client") + " " + t("cards.missing") + " · " + modeLabel(view.mode) + " · " + channel);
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
    setText(el.heroTagMode, modeLabel(view.mode));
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
    setPlayIcon(view.running ? "stop" : view.busy ? "close" : "play");
    setText(el.playLabel, view.running ? t("home.stop") : view.busy ? t("home.cancel") : t("home.play"));

    if (view.running) setText(el.launchHint, t("home.hintRunning"));
    else if (view.busy) setText(el.launchHint, Math.floor(view.percent || 0) + "% · " + stageLabel(view.stage));
    else if (clientReady(view) && view.java) setText(el.launchHint, t("home.hintReady"));
    else setText(el.launchHint, t("home.hintFirst"));
  }

  function renderLaunchBar(view) {
    if (el.homeVersion) el.homeVersion.value = view.minecraftVersion || "1.8.9";
    // The installation is what the next launch installs, so it is chosen while
    // nothing is running: a switch mid-run would describe a build the running
    // game does not have, and Go refuses it for the same reason.
    const locked = !!view.busy || !!view.running;
    for (const node of $$("#home-mode [data-mode]")) {
      node.classList.toggle("is-active", node.dataset.mode === (view.mode || "forge"));
      node.disabled = locked;
    }
    if (el.homeModeLabel) {
      const label = modeLabel(view.mode);
      const optifine = view.optifine || {};
      setText(
        el.homeModeLabel,
        label === "Forge"
          ? "Forge " + (view.forgeVersion || "11.15.1.2318")
          : "Forge " + (view.forgeVersion || "11.15.1.2318") + (optifine.installed ? " + OptiFine " + (optifine.version || "") : " + OptiFine (не установлен)")
      );
    }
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
    setPill(el.integrityState, integrityLabel(view), integrityTone);
    setText(el.integrityValue, integrityLabel(view));
    setText(el.integritySub, view.integrityDetail || "");
    el.recheck.disabled = !!view.busy || !view.installed;

    setPill(el.javaState, view.java ? "Java 8" : t("cards.missing"), view.java ? "ok" : "warn");
    setText(el.javaValue, view.java ? "Java " + (view.javaVersion || "8") : t("cards.notFound"));
    setText(el.javaSub, view.java ? view.java : view.javaProblem || "");

    setPill(el.folderState, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"), view.customGameDir ? "warn" : "ok");
    setText(el.folderValue, view.gameDir || "—");
    setText(el.folderSub, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"));
  }

  function renderLastLaunch(view) {
    const record = view.lastLaunch;
    show(el.lastLaunch, !!record);
    if (!record) return;
    setText(el.lastLaunchAt, formatStamp(record.at));
    setText(el.lastLaunchMode, modeLabel(record.mode));
    setText(el.lastLaunchClient, record.client ? "Nebula Client " + record.client : t("versions.none"));
    if (!record.exited) {
      setText(el.lastLaunchExit, "—");
    } else if (record.exitCode === 0) {
      setText(el.lastLaunchExit, t("home.exitClean"));
    } else {
      setText(el.lastLaunchExit, t("home.exitCode") + " " + record.exitCode);
    }
    setText(el.lastLaunchUptime, record.uptimeMs ? formatDuration(record.uptimeMs) : "—");
  }

  function formatStamp(value) {
    const text = String(value || "");
    if (!text) return "—";
    const date = new Date(text);
    if (Number.isNaN(date.getTime())) return text;
    const parts = [
      String(date.getDate()).padStart(2, "0") + "." + String(date.getMonth() + 1).padStart(2, "0") + "." + date.getFullYear(),
      String(date.getHours()).padStart(2, "0") + ":" + String(date.getMinutes()).padStart(2, "0"),
    ];
    return parts.join(" · ");
  }

  function formatDuration(milliseconds) {
    const total = Math.max(0, Math.round(Number(milliseconds) / 1000));
    const hours = Math.floor(total / 3600);
    const minutes = Math.floor((total % 3600) / 60);
    const seconds = total % 60;
    if (hours) return hours + (app.lang === "en" ? " h " : " ч ") + minutes + (app.lang === "en" ? " min" : " мин");
    if (minutes) return minutes + (app.lang === "en" ? " min " : " мин ") + seconds + (app.lang === "en" ? " s" : " с");
    return seconds + (app.lang === "en" ? " s" : " с");
  }

  // renderAccount paints the account the launcher launches as: the real
  // Minecraft name and the UUID, or that nobody is signed in. It never
  // invents a player.
  function renderAccount(view) {
    const account = view.account || { signedIn: false, status: "signed-out" };
    const signed = !!account.signedIn;
    const name = signed ? account.name || "—" : t("account.none");

    if (el.sideFace) {
      if (signed && account.avatar) {
        el.sideFace.src = account.avatar;
        show(el.sideFace, true);
        show(el.sideAvatar, false);
      } else {
        show(el.sideFace, false);
        show(el.sideAvatar, true);
        setText(el.sideAvatar, (signed ? name : "N").slice(0, 1));
      }
    }

    setText(el.heroAccount, name);
    if (el.heroFace) {
      if (signed && account.avatar) {
        el.heroFace.src = account.avatar;
        show(el.heroFace, true);
      } else {
        show(el.heroFace, false);
      }
    }
    const waiting = view.signInState === "waiting";
    if (el.heroSignIn) {
      show(el.heroSignIn, !signed || waiting);
      setText(el.heroSignIn, waiting ? t("account.cancel") : t("account.signIn"));
    }
    show(el.heroSignOut, signed && !waiting);

    setText(el.accountName, name);
    setText(el.accountUuid, signed ? account.uuid || "" : "");
    show(el.accountUuid, signed && !!account.uuid);
    if (signed) {
      const licensed = !!account.entitled;
      setText(el.accountLicense, licensed ? t("account.licensed") : t("account.unlicensed"));
      el.accountLicense.classList.toggle("ok", licensed);
      el.accountLicense.classList.toggle("warn", !licensed);
    } else {
      setText(el.accountLicense, waiting ? t("account.waiting") : view.clientIdConfigured === false ? t("account.playFirst") : "");
      el.accountLicense.classList.remove("ok");
      el.accountLicense.classList.toggle("warn", !waiting);
    }
    show(el.accountSignIn, !signed && !waiting);
    show(el.accountSignOut, signed);
    show(el.accountRefresh, signed);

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

  /* -------------------------------- profile ------------------------------- */

  function renderProfile(view) {
    const profile = view.profile || {};
    const optifine = view.optifine || {};
    setText(el.profileName, profile.name || "1.8.9-forge");
    setText(el.settingsProfile, "Minecraft " + (profile.minecraft || view.minecraftVersion || "1.8.9") + " · Forge " + (profile.forge || view.forgeVersion || ""));
    setText(el.profileDir, profile.dir || view.gameDir || "—");
    setPill(
      el.profileState,
      profile.prepared ? t("versions.ready") : t("versions.notReady"),
      profile.prepared ? "ok" : "warn"
    );

    for (const node of $$("#profile-mode [data-mode]")) {
      node.classList.toggle("is-active", node.dataset.mode === (view.mode || "forge"));
    }
    for (const node of $$("#profile-mode [data-mode]")) {
      node.disabled = !!view.busy || !!view.running;
    }
    el.profileInstall.disabled = !!view.busy || !!view.running;
    el.profileClient.disabled = !!view.busy || !!view.running;
    el.profileCheck.disabled = !!view.busy || !view.installed;
    el.profileRemove.disabled = !!view.busy || !!view.running;

    // OptiFine is only a subject of this card when the mode installs it; the
    // plain mode says so instead of offering a mod it would remove.
    const required = !!optifine.required;
    setPill(
      el.optifineState,
      !required ? t("optifine.notRequired") : optifine.installed ? t("optifine.installed") : t("optifine.missing"),
      !required ? "" : optifine.installed ? "ok" : "warn"
    );
    setText(el.optifineDetail, optifine.detail || "");
    el.optifinePage.disabled = false;
    el.optifineFile.disabled = !!view.running;
  }

  /* ------------------------------- versions ------------------------------- */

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

  // renderVersions builds the list from the state and then applies the search
  // box and the sort the page shows. Nothing in it is a version the launcher
  // does not have: 1.8.9 is what the product supports, and the rows say what
  // is installed rather than what could be.
  function renderVersions() {
    const view = app.view;
    if (!view || !el.versionsList) return;
    const profile = view.profile || {};
    const optifine = view.optifine || {};
    const rows = [];

    rows.push({
      text: t("versions.launcher") + " v" + (view.launcherVersion || ""),
      installed: true,
      node: versionsRow("download", t("versions.launcher"), t("versions.launcherHint"), [
        { text: t("versions.installed") },
        { text: "v" + (view.launcherVersion || ""), strong: true },
      ]),
    });

    rows.push({
      text: t("versions.client") + " " + (view.clientVersion || t("versions.none")),
      installed: clientReady(view),
      node: versionsRow("package", t("versions.client"), view.clientDetail || t("versions.clientHint"), view.clientVersion
        ? [{ text: t("versions.installed") }, { text: view.clientVersion, strong: true }]
        : [{ text: t("versions.none") }]),
    });

    rows.push({
      text: "Minecraft " + (profile.minecraft || view.minecraftVersion || "1.8.9"),
      installed: !!profile.prepared,
      node: versionsRow("cpu", t("versions.minecraft"), t("versions.minecraftHint"), [
        { text: profile.minecraft || view.minecraftVersion || "1.8.9", strong: true },
        { text: profile.prepared ? t("versions.ready") : t("versions.notReady") },
      ]),
    });

    rows.push({
      text: "Forge " + (profile.forge || view.forgeVersion || ""),
      installed: !!profile.prepared,
      node: versionsRow("versions", t("versions.forge"), t("versions.forgeHint"), [
        { text: profile.forge || view.forgeVersion || "", strong: true },
      ]),
    });

    rows.push({
      text: "OptiFine " + (optifine.installed ? optifine.version || "" : t("optifine.missing")),
      installed: !!optifine.installed,
      node: versionsRow("rocket", "OptiFine", optifine.required ? t("versions.optifinePage") : t("optifine.notRequired"),
        optifine.installed
          ? [{ text: t("optifine.installed") }, { text: optifine.version || "", strong: true }]
          : [{ text: t("optifine.missing") }]),
    });

    rows.push({
      text: "Java " + (view.javaVersion || t("versions.notFound")),
      installed: !!view.java,
      node: versionsRow("java", t("versions.java"), view.java || view.javaProblem || t("versions.javaHint"),
        view.javaVersion ? [{ text: view.javaVersion, strong: true }] : [{ text: t("versions.notFound") }]),
    });

    const query = ((el.versionsSearch && el.versionsSearch.value) || "").trim().toLowerCase();
    let list = rows.filter((row) => !query || row.text.toLowerCase().includes(query));
    const sort = (el.versionsSort && el.versionsSort.value) || "default";
    if (sort === "name") list = list.slice().sort((first, second) => first.text.localeCompare(second.text));
    if (sort === "installed") list = list.slice().sort((first, second) => Number(second.installed) - Number(first.installed));

    el.versionsList.replaceChildren(...list.map((row) => row.node));
    show(el.versionsEmpty, list.length === 0);
  }

  /* -------------------------------- servers ------------------------------- */

  function renderServers(view) {
    if (!el.serversList) return;
    const list = view.servers || [];
    el.serversList.replaceChildren(...list.map(serverRow));
    show(el.serversEmpty, list.length === 0);
  }

  // serverRow draws one favourite. Its status is exactly what the last query
  // said: a server that did not answer says so, and shows no player count.
  function serverRow(entry) {
    const node = document.createElement("article");
    node.className = "server-row";

    const mark = document.createElement("span");
    mark.className = "versions-icon";
    mark.innerHTML = icon("server");

    const text = document.createElement("div");
    text.className = "versions-text";
    const name = document.createElement("strong");
    name.textContent = entry.name || entry.address;
    const detail = document.createElement("span");
    detail.textContent = [entry.address, entry.motd].filter(Boolean).join(" · ");
    text.append(name, detail);

    const side = document.createElement("div");
    side.className = "versions-side";
    const pill = document.createElement("span");
    if (entry.online) {
      pill.className = "pill is-ok";
      pill.textContent = t("servers.online");
    } else if (entry.checked) {
      pill.className = "pill is-warn";
      pill.textContent = t("servers.offline");
    } else {
      pill.className = "pill";
      pill.textContent = t("servers.unchecked");
    }
    side.append(pill);

    if (entry.online) {
      const players = document.createElement("span");
      players.textContent = entry.players + "/" + entry.max;
      side.append(players);
      if (entry.latencyMs) {
        const latency = document.createElement("span");
        latency.textContent = entry.latencyMs + " ms";
        side.append(latency);
      }
    }

    const remove = document.createElement("button");
    remove.type = "button";
    remove.className = "icon-btn";
    remove.dataset.server = entry.id;
    remove.title = t("servers.remove");
    remove.innerHTML = icon("trash");
    side.append(remove);

    node.append(mark, text, side);
    if (entry.checked && !entry.online && entry.error) {
      const reason = document.createElement("p");
      reason.className = "server-reason";
      reason.textContent = entry.error;
      node.append(reason);
    }
    return node;
  }

  /* -------------------------------- skins --------------------------------- */

  const SKINS_STATUS = {
    missing: { key: "skins.stateMissing", tone: "warn" },
    idle: { key: "skins.stateIdle", tone: "warn" },
    waiting: { key: "skins.stateWaiting", tone: "busy" },
    uploading: { key: "skins.stateUploading", tone: "busy" },
    removing: { key: "skins.stateRemoving", tone: "busy" },
    linked: { key: "skins.stateLinked", tone: "ok" },
    error: { key: "skins.stateError", tone: "bad" },
  };

  // renderSkins paints the launcher's own connection to Nebula Skins: who it
  // is connected as, the code the player types on the site, the skin on
  // screen and the last skins. Every control it offers calls a bound method,
  // and every picture it draws came from Go as a data URL.
  function renderSkins(view) {
    if (!el.skinsState) return;
    const skins = (view && view.skins) || { configured: false, linked: false, status: "missing" };
    const status = SKINS_STATUS[skins.status] ? skins.status : skins.linked ? "linked" : "idle";
    const config = SKINS_STATUS[status];
    const linked = !!skins.linked;
    const waiting = status === "waiting";
    const busy = status === "uploading" || status === "removing";
    const signed = signedIn(view);

    setPill(el.skinsState, t(config.key), config.tone);
    setText(el.skinsName, linked ? skins.name || "—" : t("skins.stateIdle"));
    setText(el.skinsUuid, linked ? skins.uuid || "" : "");
    show(el.skinsUuid, linked && !!skins.uuid);

    let hint = "skins.idleHint";
    if (!skins.configured) hint = "skins.missingHint";
    else if (waiting) hint = "skins.waitingHint";
    else if (linked) hint = "skins.linkedHint";
    else if (!signed) hint = "skins.signInHint";
    setText(el.skinsHint, skins.detail || t(hint));

    show(el.skinsCodeRow, waiting && !!skins.code);
    setText(el.skinsCode, skins.code || "—");
    show(el.skinsAddress, waiting && !!skins.url);
    setText(el.skinsAddress, skins.url || "");

    show(el.skinsConnect, !linked);
    el.skinsConnect.disabled = !skins.configured || !signed || waiting || busy;
    setText(el.skinsConnect, t("skins.connect"));
    show(el.skinsCancel, waiting);
    el.skinsCancel.disabled = !waiting;
    setText(el.skinsCancel, t("skins.cancel"));
    show(el.skinsDisconnect, linked);
    el.skinsDisconnect.disabled = busy;
    setText(el.skinsDisconnect, t("skins.disconnect"));
    el.skinsRefresh.disabled = busy || !linked;

    // The model the page uploads with: what the player last chose, and the
    // service's own model until they choose.
    if (!app.skinsModelChosen) {
      app.skinsModel = skins.model === "slim" ? "slim" : "classic";
    }
    for (const node of $$("[data-model]")) {
      node.classList.toggle("is-active", node.dataset.model === app.skinsModel);
    }
    setPill(el.skinsModelState, app.skinsModel === "slim" ? t("skins.slim") : t("skins.classic"), "");

    const canUpload = linked && !waiting && !busy;
    el.skinsChoose.disabled = !canUpload;
    el.skinsUpload.disabled = !canUpload || !app.skinsFile;
    el.skinsDelete.disabled = !canUpload || !skins.skin;

    // The preview shows the skin on screen, or the file the player picked and
    // has not sent yet.
    SKIN.model = app.skinsModel;
    const preview = (skins.skin && skins.skin.preview) || app.skinsFile || "";
    setSkinTexture(preview);
    drawSkin();
    if (preview && SKIN.failed) setText(el.skinsPreviewHint, t("skins.previewFailed"));
    else setText(el.skinsPreviewHint, preview ? t("skins.previewHint") : t("skins.previewEmpty"));

    const history = skins.history || [];
    el.skinsHistoryList.replaceChildren(...history.map(historyRow));
    show(el.skinsHistoryEmpty, history.length === 0);
  }

  // historyRow is one skin of the history: its face, its model and when it
  // was set. The face is the head of the skin's own texture, cropped by the
  // box it is drawn in — no picture of our own is invented for it.
  function historyRow(entry) {
    const node = document.createElement("article");
    node.className = "skin-row";
    if (entry.current) node.classList.add("is-current");

    const thumb = document.createElement("span");
    thumb.className = "skin-thumb";
    if (entry.preview) {
      const image = document.createElement("img");
      image.src = entry.preview;
      image.alt = "";
      image.draggable = false;
      thumb.append(image);
    } else {
      thumb.innerHTML = icon("user");
    }

    const text = document.createElement("div");
    text.className = "skin-text";
    const name = document.createElement("strong");
    const model = entry.model === "slim" ? t("skins.slim") : t("skins.classic");
    name.textContent = model + (entry.current ? " · " + t("skins.current") : "");
    const detail = document.createElement("span");
    detail.textContent = [
      entry.updatedAt ? String(entry.updatedAt).slice(0, 10) : "",
      entry.width && entry.height ? entry.width + "×" + entry.height : "",
      (entry.sha256 || "").slice(0, 8),
    ].filter(Boolean).join(" · ");
    text.append(name, detail);

    const side = document.createElement("span");
    side.className = "skin-side";
    side.innerHTML = icon(entry.current ? "check" : "package");

    node.append(thumb, text, side);
    return node;
  }

  /* ----------------------------- skins preview ----------------------------- */

  // One real box model, not a drawn figure: every face of every box is the
  // texture's own rectangle, mapped onto the face with the UV layout of a
  // Minecraft skin — 64×64 with a second layer, or the legacy 64×32 — and seen
  // through an orthographic projection the pointer rotates. The texture
  // arrives from Go as a data URL, so the page loads nothing.

  const SKIN = {
    image: null,
    key: "",
    failed: false,
    model: "classic",
    yaw: -0.62,
    pitch: 0.16,
    drag: null,
  };

  const SKIN_FACES = ["front", "back", "right", "left", "top", "bottom"];

  const SKIN_NORMALS = {
    front: [0, 0, 1],
    back: [0, 0, -1],
    right: [1, 0, 0],
    left: [-1, 0, 0],
    top: [0, 1, 0],
    bottom: [0, -1, 0],
  };

  // The palette's own flat surfaces, which is what a model without a skin is
  // drawn with: no invented character and no borrowed picture.
  const SKIN_PLACEHOLDER = {
    front: "#1b2735",
    back: "#131c27",
    right: "#182230",
    left: "#182230",
    top: "#232f3f",
    bottom: "#0e151d",
  };

  // skinFaces is the six texture rectangles of one box: the top and the
  // bottom first, then the four sides, which is how a skin's net unfolds.
  function skinFaces(base, width, height, depth) {
    const [u, v] = base;
    return {
      top: [u + depth, v, width, depth],
      bottom: [u + depth + width, v, width, depth],
      right: [u, v + depth, depth, height],
      front: [u + depth, v + depth, width, height],
      left: [u + depth + width, v + depth, depth, height],
      back: [u + depth + width + depth, v + depth, width, height],
    };
  }

  // skinBoxes is the model one texture describes: the head, the hat, the
  // body, the jacket, the two arms, the two legs and their second layers.
  // A slim skin narrows the arms by one pixel, and the legacy 64×32 layout
  // has no second layer and reuses the right side's rectangles for the left
  // limbs, which is what that layout always did.
  function skinBoxes(slim, legacy) {
    const arm = slim ? 3 : 4;
    const boxes = [];

    const add = (width, height, depth, x, y, z, base, layer) => {
      boxes.push({
        size: [width, height, depth],
        at: [x, y, z],
        faces: skinFaces(base, width, height, depth),
      });
      if (!layer) return;
      // The second layer is half a pixel out on every side: that is the hat,
      // the jacket, the sleeves and the trousers a skin draws on it.
      boxes.push({
        size: [width + 1, height + 1, depth + 1],
        at: [x - 0.5, y - 0.5, z - 0.5],
        faces: skinFaces(layer, width, height, depth),
      });
    };

    // Feet at y = 0, the hips at 12, the shoulders at 24 and the crown at 32:
    // one pixel of a skin is one sixteenth of the box it draws.
    add(8, 8, 8, -4, 24, -4, [0, 0], legacy ? null : [32, 0]);
    add(8, 12, 4, -4, 12, -2, [16, 16], legacy ? null : [16, 32]);
    add(arm, 12, 4, -4 - arm, 12, -2, [40, 16], legacy ? null : [40, 32]);
    add(arm, 12, 4, 4, 12, -2, legacy ? [40, 16] : [32, 48], legacy ? null : [48, 48]);
    add(4, 12, 4, -4, 0, -2, [0, 16], legacy ? null : [0, 32]);
    add(4, 12, 4, 0, 0, -2, legacy ? [0, 16] : [16, 48], legacy ? null : [0, 48]);

    return boxes;
  }

  // skinCorners is one face's four corners in the order the texture is read:
  // its top left, its top right, its bottom right and its bottom left, as the
  // face is seen from outside the box.
  function skinCorners(box, name) {
    const [x, y, z] = box.at;
    const [w, h, d] = box.size;
    const x1 = x + w;
    const y1 = y + h;
    const z1 = z + d;
    switch (name) {
      case "front":
        return [[x, y1, z1], [x1, y1, z1], [x1, y, z1], [x, y, z1]];
      case "back":
        return [[x1, y1, z], [x, y1, z], [x, y, z], [x1, y, z]];
      case "right":
        return [[x1, y1, z1], [x1, y1, z], [x1, y, z], [x1, y, z1]];
      case "left":
        return [[x, y1, z], [x, y1, z1], [x, y, z1], [x, y, z]];
      case "top":
        return [[x, y1, z], [x1, y1, z], [x1, y1, z1], [x, y1, z1]];
      default:
        return [[x, y, z1], [x1, y, z1], [x1, y, z], [x, y, z]];
    }
  }

  // turn rotates one point around the model's own middle: the pointer's
  // horizontal move turns the model, and its vertical move tips it.
  function turn(point) {
    const yawCos = Math.cos(SKIN.yaw);
    const yawSin = Math.sin(SKIN.yaw);
    const pitchCos = Math.cos(SKIN.pitch);
    const pitchSin = Math.sin(SKIN.pitch);
    const x = point[0] * yawCos + point[2] * yawSin;
    const z = -point[0] * yawSin + point[2] * yawCos;
    const y = point[1];
    return [x, y * pitchCos - z * pitchSin, y * pitchSin + z * pitchCos];
  }

  function drawSkin() {
    const canvas = el.skinsCanvas;
    if (!canvas) return;
    const size = Math.round(canvas.clientWidth || 0);
    if (!size) return;
    const ratio = Math.min(2, window.devicePixelRatio || 1);
    if (canvas.width !== Math.round(size * ratio)) {
      canvas.width = Math.round(size * ratio);
      canvas.height = Math.round(size * ratio);
    }
    const ctx = canvas.getContext("2d");
    if (!ctx) return;
    ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
    ctx.clearRect(0, 0, size, size);

    // The one glow the launcher already uses behind the mark.
    const glow = ctx.createRadialGradient(size / 2, size * 0.4, 0, size / 2, size * 0.4, size * 0.56);
    glow.addColorStop(0, "rgba(22, 140, 255, 0.16)");
    glow.addColorStop(1, "rgba(10, 14, 22, 0)");
    ctx.fillStyle = glow;
    ctx.fillRect(0, 0, size, size);

    const image = SKIN.image;
    const legacy = !!image && (image.naturalHeight || image.height) === 32;
    const boxes = skinBoxes(!legacy && SKIN.model === "slim", legacy);

    // The model stands 32 pixels tall, and the picture gives it a little air
    // on every side: a 40-pixel frame is what the canvas shows.
    const scale = size / 40;
    const middle = [0, 16, 0];
    const faces = [];

    for (const box of boxes) {
      for (const name of SKIN_FACES) {
        const rect = box.faces[name];
        if (!rect) continue;
        const normal = turn(SKIN_NORMALS[name]);
        if (normal[2] <= 0.001) continue;
        const corners = skinCorners(box, name).map((corner) =>
          turn([corner[0] - middle[0], corner[1] - middle[1], corner[2] - middle[2]]));
        const depth = (corners[0][2] + corners[1][2] + corners[2][2] + corners[3][2]) / 4;
        faces.push({ rect, corners, depth, name });
      }
    }
    faces.sort((first, second) => first.depth - second.depth);

    for (const face of faces) {
      const points = face.corners.map((corner) => [
        size / 2 + corner[0] * scale,
        size / 2 + 6 - corner[1] * scale,
      ]);
      if (!image) {
        ctx.fillStyle = SKIN_PLACEHOLDER[face.name] || SKIN_PLACEHOLDER.front;
        ctx.beginPath();
        ctx.moveTo(points[0][0], points[0][1]);
        for (let i = 1; i < points.length; i += 1) ctx.lineTo(points[i][0], points[i][1]);
        ctx.closePath();
        ctx.fill();
        continue;
      }
      drawFace(ctx, image, face.rect, points, ratio);
    }
  }

  // drawFace maps one texture rectangle onto one projected face. The corners
  // of a plane under an orthographic projection are a parallelogram, so one
  // affine transform is an exact mapping: the texture's own pixels land where
  // the skin's UV layout says they do, and a transparent pixel of the second
  // layer stays transparent.
  function drawFace(ctx, image, rect, points, ratio) {
    const [u, v, w, h] = rect;
    if (!w || !h) return;
    const a = (points[1][0] - points[0][0]) / w;
    const b = (points[1][1] - points[0][1]) / w;
    const c = (points[3][0] - points[0][0]) / h;
    const d = (points[3][1] - points[0][1]) / h;
    const e = points[0][0] - a * u - c * v;
    const f = points[0][1] - b * u - d * v;

    ctx.save();
    ctx.beginPath();
    ctx.moveTo(points[0][0], points[0][1]);
    ctx.lineTo(points[1][0], points[1][1]);
    ctx.lineTo(points[2][0], points[2][1]);
    ctx.lineTo(points[3][0], points[3][1]);
    ctx.closePath();
    ctx.clip();
    ctx.setTransform(a * ratio, b * ratio, c * ratio, d * ratio, e * ratio, f * ratio);
    ctx.imageSmoothingEnabled = false;
    ctx.drawImage(image, u, v, w, h, u, v, w, h);
    ctx.restore();
  }

  // setSkinTexture loads the texture the page shows, and reads it again only
  // when it changed. An image the browser refuses, or one that is not 64×64 or
  // 64×32, is a sentence and the model's own layout — never a broken model.
  function setSkinTexture(dataURL) {
    const address = dataURL || "";
    if (SKIN.key === address) return;
    SKIN.key = address;
    SKIN.image = null;
    SKIN.failed = false;
    if (!address) return;
    const image = new Image();
    image.onload = () => {
      if (SKIN.key !== address) return;
      if (!validSkin(image)) {
        SKIN.failed = true;
        setText(el.skinsPreviewHint, t("skins.previewFailed"));
        drawSkin();
        return;
      }
      SKIN.image = image;
      drawSkin();
    };
    image.onerror = () => {
      if (SKIN.key !== address) return;
      SKIN.failed = true;
      setText(el.skinsPreviewHint, t("skins.previewFailed"));
      drawSkin();
    };
    image.src = address;
  }

  // validSkin is §4's shape: 64×64, or the legacy 64×32.
  function validSkin(image) {
    const width = image.naturalWidth || image.width;
    const height = image.naturalHeight || image.height;
    return width === 64 && (height === 64 || height === 32);
  }

  /* ------------------------------ account acts ---------------------------- */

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

  /* -------------------------------- skins acts ---------------------------- */

  async function skinsConnect() {
    hideBanner();
    try {
      const next = await call("SkinsConnect");
      if (next) render(next);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function skinsCancel() {
    try {
      const next = await call("SkinsCancel");
      if (next) render(next);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function skinsDisconnect() {
    try {
      const next = await call("SkinsDisconnect");
      if (next) render(next);
      notify("info", t("skins.disconnected"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function skinsRefresh() {
    el.skinsRefresh.disabled = true;
    try {
      const next = await call("SkinsRefresh");
      if (next) render(next);
      notify("ok", t("skins.refreshed"));
    } catch (err) {
      notify("bad", claimError(err));
    } finally {
      el.skinsRefresh.disabled = false;
    }
  }

  function pickSkinFile() {
    if (!el.skinsFile) return;
    el.skinsFile.value = "";
    el.skinsFile.click();
  }

  // readSkinFile checks the file the player picked before anything is sent: a
  // PNG, at most 64 KiB, and 64×64 or 64×32. The same rules are checked
  // again in Go, which is the side the service answers.
  function readSkinFile(file) {
    if (!file) return;
    const refuse = (key) => {
      app.skinsFile = null;
      el.skinsUpload.disabled = true;
      setText(el.skinsFileHint, t(key));
      el.skinsFileHint.classList.add("warn");
    };
    if (file.type && file.type !== "image/png") {
      refuse("skins.fileNotPng");
      return;
    }
    if (file.size > 65536) {
      refuse("skins.fileTooLarge");
      return;
    }
    const reader = new FileReader();
    reader.onerror = () => refuse("skins.fileNotPng");
    reader.onload = () => {
      const dataURL = String(reader.result || "");
      const image = new Image();
      image.onload = () => {
        if (!validSkin(image)) {
          refuse("skins.fileBadSize");
          return;
        }
        app.skinsFile = dataURL;
        el.skinsFileHint.classList.remove("warn");
        setText(el.skinsFileHint, (file.name || "skin.png") + " · " + formatBytes(file.size));
        el.skinsUpload.disabled = false;
        // The preview shows the file before it is sent, with the model the
        // page would upload it as.
        SKIN.model = app.skinsModel;
        setSkinTexture(dataURL);
        drawSkin();
      };
      image.onerror = () => refuse("skins.fileNotPng");
      image.src = dataURL;
    };
    reader.readAsDataURL(file);
  }

  async function uploadSkin() {
    if (!app.skinsFile) return;
    el.skinsUpload.disabled = true;
    notify("info", t("skins.stateUploading"));
    try {
      const next = await call("UploadSkin", app.skinsModel, app.skinsFile);
      if (next) render(next);
      app.skinsFile = null;
      if (el.skinsFile) el.skinsFile.value = "";
      setText(el.skinsFileHint, t("skins.noFile"));
      notify("ok", t("toasts.saved"));
    } catch (err) {
      notify("bad", claimError(err));
    } finally {
      if (el.skinsUpload) el.skinsUpload.disabled = !app.skinsFile;
    }
  }

  async function deleteSkin() {
    const remove = await confirmDialog({
      title: t("skins.removeTitle"),
      text: t("skins.removeText"),
      confirm: t("skins.remove"),
    });
    if (!remove) return;
    try {
      const next = await call("DeleteSkin");
      if (next) render(next);
      notify("ok", t("toasts.saved"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  function chooseSkinModel(model) {
    app.skinsModel = model === "slim" ? "slim" : "classic";
    app.skinsModelChosen = true;
    for (const node of $$("[data-model]")) {
      node.classList.toggle("is-active", node.dataset.model === app.skinsModel);
    }
    setPill(el.skinsModelState, app.skinsModel === "slim" ? t("skins.slim") : t("skins.classic"), "");
    SKIN.model = app.skinsModel;
    drawSkin();
  }

  /* -------------------------------- settings ------------------------------ */

  function renderSettings(view) {
    const memory = String(view.memoryMB || 2048);
    if (el.memory.querySelector('option[value="' + memory + '"]')) el.memory.value = memory;

    if (document.activeElement !== el.setGameDir) el.setGameDir.value = view.gameDir || "";
    setText(el.gameHint, view.customGameDir ? t("cards.customDir") : t("cards.defaultDir"));
    el.gameHint.classList.remove("warn");

    setText(el.setMc, "Minecraft " + (view.minecraftVersion || "") + " · Forge " + (view.forgeVersion || ""));

    setText(el.setJava, view.java ? "Java " + (view.javaVersion || "8") : t("cards.notFound"));
    setText(el.setJavaPath, view.java || "");
    show(el.setJavaProblem, !!view.javaProblem);
    setText(el.setJavaProblem, view.javaProblem || "");

    if (document.activeElement !== el.setWindowW) el.setWindowW.value = view.windowWidth || "";
    if (document.activeElement !== el.setWindowH) el.setWindowH.value = view.windowHeight || "";
    if (document.activeElement !== el.setJvm) el.setJvm.value = view.jvmArgs || "";

    if (document.activeElement !== el.language) el.language.value = view.language || "";
    setText(el.languageHint, t("settings.languageHint"));
    el.animations.checked = view.animations !== false;
    setText(el.animationsHint, view.animations === false ? t("settings.animationsOff") : t("settings.animationsOn"));

    setText(el.setLauncher, "v" + (view.launcherVersion || ""));
    show(el.settingsUpdateLauncher, !!(view.launcherUpdate && view.launcherUpdate.available));
    setText(
      el.launcherHint,
      (view.launcherUpdate && view.launcherUpdate.message) || (view.launcherLatest ? "v" + view.launcherLatest : "")
    );
    el.launcherHint.classList.toggle("warn", !!(view.launcherUpdate && view.launcherUpdate.configured === false));

    setText(el.setLogFile, view.logFile || "—");
    setText(el.setPlatform, (view.platform || "") + " · " + (view.channel || "stable"));
    setText(el.setInstallDir, view.installDir || "—");
    setText(el.setIntegrity, integrityLabel(view));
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

  /* --------------------------------- menus -------------------------------- */

  function closeMenus() {
    for (const menu of [el.notifMenu, el.accountMenu]) show(menu, false);
    for (const button of [el.notifButton, el.topAccount]) {
      if (button) button.setAttribute("aria-expanded", "false");
    }
  }

  function toggleMenu(menu, button) {
    const open = !!(menu && !menu.hidden);
    closeMenus();
    if (open || !menu) return;
    show(menu, true);
    if (button) button.setAttribute("aria-expanded", "true");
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
    for (const node of $$(".side-link")) {
      node.classList.toggle("is-active", node.dataset.page === page);
    }
    closeMenus();
    const content = $(".content");
    if (content) content.scrollTop = 0;
    // The preview is drawn once the page is visible: a canvas that is hidden
    // has no width, and a model drawn into nothing is not a model.
    if (page === "skins") drawSkin();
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
    if (!signedIn(view)) {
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
        renderNotifications(app.view || {});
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

  async function setMode(mode) {
    try {
      const next = await call("SetMode", mode);
      if (next) render(next);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function applyWindow() {
    const width = Number(el.setWindowW.value);
    const height = Number(el.setWindowH.value);
    try {
      const next = await call("SetWindow", width, height);
      if (next) render(next);
      el.windowHint.classList.remove("warn");
      setText(el.windowHint, t("settings.windowSaved"));
    } catch (err) {
      el.windowHint.classList.add("warn");
      setText(el.windowHint, err && err.message ? err.message : String(err));
    }
  }

  async function applyJVM() {
    try {
      const next = await call("SetJVMArgs", el.setJvm.value || "");
      if (next) render(next);
      el.jvmHint.classList.remove("warn");
      setText(el.jvmHint, t("settings.jvmSaved"));
    } catch (err) {
      el.jvmHint.classList.add("warn");
      setText(el.jvmHint, err && err.message ? err.message : String(err));
    }
  }

  async function setAnimations(on) {
    try {
      const next = await call("SetAnimations", !!on);
      if (next) render(next);
      notify("ok", t("toasts.saved"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function openOptiFinePage() {
    try {
      await call("OpenOptiFinePage");
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function pickOptiFineFile() {
    try {
      const next = await call("PickOptiFineFile");
      if (next) render(next);
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function prepareProfile() {
    hideBanner();
    app.percent = 0;
    el.bar.style.width = "0%";
    show(el.progress, true);
    el.profileInstall.disabled = true;
    try {
      const next = await call("PrepareProfile");
      if (next) render(next);
    } catch (err) {
      showError({ code: "prepare", message: claimError(err) });
    } finally {
      el.profileInstall.disabled = false;
    }
  }

  async function removeProfile() {
    const remove = await confirmDialog({
      title: t("versions.removeTitle"),
      text: t("versions.removeText"),
      confirm: t("versions.remove"),
    });
    if (!remove) return;
    try {
      const next = await call("RemoveProfile");
      if (next) render(next);
      notify("ok", t("versions.removed"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function addServer() {
    const address = (el.serverAddress.value || "").trim();
    const name = (el.serverName.value || "").trim();
    if (!address) {
      el.serversHint.classList.add("warn");
      setText(el.serversHint, t("servers.addHint"));
      return;
    }
    el.serverAdd.disabled = true;
    try {
      const next = await call("ServersAdd", name, address);
      if (next) render(next);
      el.serverAddress.value = "";
      el.serverName.value = "";
      el.serversHint.classList.remove("warn");
      setText(el.serversHint, t("servers.added"));
      notify("ok", t("servers.added"));
    } catch (err) {
      el.serversHint.classList.add("warn");
      setText(el.serversHint, err && err.message ? err.message : String(err));
    } finally {
      el.serverAdd.disabled = false;
    }
  }

  async function removeServer(id) {
    if (!id) return;
    try {
      const next = await call("ServersRemove", id);
      if (next) render(next);
      notify("ok", t("servers.removed"));
    } catch (err) {
      notify("bad", claimError(err));
    }
  }

  async function refreshServers() {
    el.serversRefresh.disabled = true;
    setText(el.serversHint, "");
    try {
      const next = await call("ServersRefresh");
      if (next) render(next);
      notify("ok", t("servers.checked"));
    } catch (err) {
      notify("bad", claimError(err));
    } finally {
      el.serversRefresh.disabled = false;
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
      renderNotifications(app.view || {});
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
    for (const node of $$("[data-page]")) {
      if (node.tagName !== "BUTTON") continue;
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
    for (const node of $$("#home-mode [data-mode]")) {
      node.addEventListener("click", () => setMode(node.dataset.mode));
    }
    for (const node of $$("#profile-mode [data-mode]")) {
      node.addEventListener("click", () => setMode(node.dataset.mode));
    }
    for (const node of $$("[data-model]")) {
      node.addEventListener("click", () => chooseSkinModel(node.dataset.model));
    }

    el.play.addEventListener("click", togglePlay);
    el.cancel.addEventListener("click", () => call("Cancel").catch(claimError));
    el.homeRefresh.addEventListener("click", refresh);
    el.homeNews.addEventListener("click", () => go("news"));
    el.homeSettings.addEventListener("click", () => go("settings"));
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
    el.settingsAbout.addEventListener("click", () => go("about"));
    el.settingsApplyWindow.addEventListener("click", applyWindow);
    el.settingsApplyJvm.addEventListener("click", applyJVM);

    el.profileInstall.addEventListener("click", prepareProfile);
    el.profileClient.addEventListener("click", installClient);
    el.profileCheck.addEventListener("click", checkIntegrity);
    el.profileRemove.addEventListener("click", removeProfile);
    el.optifinePage.addEventListener("click", openOptiFinePage);
    el.optifineFile.addEventListener("click", pickOptiFineFile);
    el.versionsSearch.addEventListener("input", renderVersions);
    el.versionsSort.addEventListener("change", renderVersions);

    el.serverAdd.addEventListener("click", addServer);
    el.serverAddress.addEventListener("keydown", (event) => {
      if (event.key === "Enter") addServer();
    });
    el.serversRefresh.addEventListener("click", refreshServers);
    el.serversList.addEventListener("click", (event) => {
      const button = event.target.closest("[data-server]");
      if (button) removeServer(button.dataset.server);
    });

    if (el.aboutOpenInstall) el.aboutOpenInstall.addEventListener("click", () => openFolder("install"));
    if (el.aboutOpenGame) el.aboutOpenGame.addEventListener("click", () => openFolder("game"));
    if (el.aboutOpenLogs) el.aboutOpenLogs.addEventListener("click", () => openFolder("logs"));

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
      if (event.key !== "Escape") return;
      if (!el.modal.hidden) closeModal(false);
      closeMenus();
    });
    document.addEventListener("click", (event) => {
      if (!(event.target instanceof Element)) return;
      if (!event.target.closest(".menu-anchor")) closeMenus();
    });

    el.notifButton.addEventListener("click", (event) => {
      event.stopPropagation();
      toggleMenu(el.notifMenu, el.notifButton);
    });
    el.topAccount.addEventListener("click", (event) => {
      event.stopPropagation();
      toggleMenu(el.accountMenu, el.topAccount);
    });
    el.menuSignIn.addEventListener("click", () => {
      closeMenus();
      signInOrCancel();
    });
    el.menuSignOut.addEventListener("click", () => {
      closeMenus();
      signOut();
    });
    el.menuRefresh.addEventListener("click", () => {
      closeMenus();
      refreshAccount();
    });
    el.menuSettings.addEventListener("click", () => {
      closeMenus();
      go("settings");
      goTab("account");
    });
    el.menuAbout.addEventListener("click", () => {
      closeMenus();
      go("about");
    });
    el.accountMenuList.addEventListener("click", (event) => {
      const button = event.target.closest("[data-account]");
      if (!button) return;
      closeMenus();
      switchAccount(button.dataset.account);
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
    el.animations.addEventListener("change", () => setAnimations(el.animations.checked));

    el.skinsConnect.addEventListener("click", skinsConnect);
    el.skinsCancel.addEventListener("click", skinsCancel);
    el.skinsDisconnect.addEventListener("click", skinsDisconnect);
    el.skinsRefresh.addEventListener("click", skinsRefresh);
    el.skinsChoose.addEventListener("click", pickSkinFile);
    el.skinsUpload.addEventListener("click", uploadSkin);
    el.skinsDelete.addEventListener("click", deleteSkin);
    el.skinsFile.addEventListener("change", () => readSkinFile(el.skinsFile.files && el.skinsFile.files[0]));
    if (el.skinsCanvas) {
      const canvas = el.skinsCanvas;
      canvas.addEventListener("pointerdown", (event) => {
        SKIN.drag = { id: event.pointerId, x: event.clientX, y: event.clientY };
        canvas.classList.add("is-dragging");
        if (canvas.setPointerCapture) canvas.setPointerCapture(event.pointerId);
      });
      canvas.addEventListener("pointermove", (event) => {
        const drag = SKIN.drag;
        if (!drag || drag.id !== event.pointerId) return;
        SKIN.yaw -= (event.clientX - drag.x) * 0.012;
        SKIN.pitch = Math.max(-0.7, Math.min(0.7, SKIN.pitch + (event.clientY - drag.y) * 0.01));
        drag.x = event.clientX;
        drag.y = event.clientY;
        drawSkin();
      });
      const release = (event) => {
        if (!SKIN.drag || SKIN.drag.id !== event.pointerId) return;
        SKIN.drag = null;
        canvas.classList.remove("is-dragging");
        if (canvas.hasPointerCapture && canvas.hasPointerCapture(event.pointerId)) {
          canvas.releasePointerCapture(event.pointerId);
        }
      };
      canvas.addEventListener("pointerup", release);
      canvas.addEventListener("pointercancel", release);
    }
    window.addEventListener("resize", () => {
      if (app.page === "skins") drawSkin();
    });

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
    // The Skins page is the one place that changes while a linking attempt
    // waits, so the launcher's poll reaches it through this event alone.
    eventsApi.EventsOn("launcher:skins", (skins) => {
      if (!skins || !app.view) return;
      app.view.skins = skins;
      renderSkins(app.view);
      renderNotifications(app.view);
    });
  }

  /* ------------------------------ design mock ----------------------------- */

  // The design mock's own texture: the palette's own surfaces drawn onto a
  // 64×64 canvas, so the preview has something to draw. Only `?mock` ever
  // calls this; the real launcher is handed its textures by Go.
  function mockSkinTexture() {
    const canvas = document.createElement("canvas");
    canvas.width = 64;
    canvas.height = 64;
    const ctx = canvas.getContext("2d");
    if (!ctx) return "";
    const paint = (x, y, w, h, colour) => {
      ctx.fillStyle = colour;
      ctx.fillRect(x, y, w, h);
    };
    // The net of one skin: the head and its hat, the body and its jacket,
    // the two arms, the two legs and their second layers.
    paint(0, 0, 32, 16, "#131c27");
    paint(8, 8, 8, 8, "#e2b394");
    paint(10, 12, 2, 1, "#168cff");
    paint(14, 12, 2, 1, "#168cff");
    paint(16, 16, 24, 16, "#101722");
    paint(20, 20, 8, 12, "#0d131d");
    paint(21, 21, 6, 2, "#168cff");
    paint(40, 16, 16, 16, "#182230");
    paint(44, 20, 4, 12, "#0d131d");
    paint(32, 48, 16, 16, "#182230");
    paint(36, 52, 4, 12, "#0d131d");
    paint(0, 16, 16, 16, "#101722");
    paint(4, 20, 4, 12, "#0a0e16");
    paint(16, 48, 16, 16, "#101722");
    paint(20, 52, 4, 12, "#0a0e16");
    paint(40, 8, 8, 1, "#35b8ff");
    return canvas.toDataURL();
  }

  const MOCK_SKIN = mockSkinTexture();

  const mock = {
    view: {
      launcherVersion: "1.0.0",
      launcherLatest: "1.0.0",
      launcherUpdate: { component: "launcher", configured: true, available: false, current: "1.0.0", latest: "1.0.0", message: "up to date" },
      clientVersion: "1.0.0",
      clientStatus: "ready",
      clientDetail: "client 1.0.0 installed",
      clientLatest: "1.0.0",
      clientUpdate: { component: "client", configured: true, available: true, current: "1.0.0", latest: "1.0.1", message: "version 1.0.1 is available" },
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
      prepared: true,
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
      clientIdConfigured: true,
      signInState: "idle",
      signInDetail: "",
      mode: "forge",
      modeLabel: "Forge",
      optifine: {
        mode: "forge",
        required: false,
        installed: false,
        version: "M5",
        file: "OptiFine_1.8.9_HD_U_M5.jar",
        path: "",
        pageUrl: "optifine.net",
        detail: "",
      },
      windowWidth: 1280,
      windowHeight: 720,
      jvmArgs: "-XX:+UseG1GC",
      animations: true,
      profile: {
        name: "1.8.9-forge",
        minecraft: "1.8.9",
        forge: "11.15.1.2318",
        dir: "C:\\Users\\you\\AppData\\Roaming\\.nebula\\versions\\1.8.9-forge",
        prepared: true,
        clientReady: true,
      },
      lastLaunch: {
        at: "2026-11-25T18:40:00Z",
        mode: "forge",
        client: "1.0.0",
        minecraft: "1.8.9",
        exitCode: 0,
        uptimeMs: 2460000,
        exited: true,
      },
      servers: [
        {
          id: "play.example.com:25565",
          name: "Survival",
          address: "play.example.com:25565",
          checked: true,
          online: true,
          players: 42,
          max: 200,
          version: "1.8.9",
          motd: "Nebula test server",
          latencyMs: 38,
          error: "",
          checkedAt: "2026-11-25T18:30:00Z",
        },
        {
          id: "mc.example.org:25565",
          name: "Arena",
          address: "mc.example.org:25565",
          checked: true,
          online: false,
          players: 0,
          max: 0,
          version: "",
          motd: "",
          latencyMs: 0,
          error: "the server did not accept a connection",
          checkedAt: "2026-11-25T18:30:00Z",
        },
      ],
      account: {
        signedIn: true,
        name: "Player",
        uuid: "7c9e6679-7425-40de-944b-e07fc1f90ae7",
        avatar: "",
        entitled: true,
        status: "ready",
        detail: "Minecraft Java Edition",
        tokenExpires: "",
      },
      accounts: [],
      skins: {
        configured: true,
        linked: true,
        status: "linked",
        uuid: "7c9e6679-7425-40de-944b-e07fc1f90ae7",
        name: "Player",
        model: "classic",
        skin: {
          preview: MOCK_SKIN,
          sha256: "aa11bb22cc33",
          model: "classic",
          width: 64,
          height: 64,
          updatedAt: "2026-11-24T18:00:00Z",
          current: true,
        },
        history: [
          {
            preview: MOCK_SKIN,
            sha256: "aa11bb22cc33",
            model: "classic",
            width: 64,
            height: 64,
            updatedAt: "2026-11-24T18:00:00Z",
            current: true,
          },
          {
            preview: "",
            sha256: "dd44ee55ff66",
            model: "slim",
            width: 64,
            height: 64,
            updatedAt: "2026-11-20T12:00:00Z",
            current: false,
          },
        ],
        code: "",
        url: "",
        detail: "",
      },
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
      case "SetMode":
        mock.view.mode = args[0] === "forge-optifine" ? "forge-optifine" : "forge";
        mock.view.modeLabel = mock.view.mode === "forge-optifine" ? "Forge + OptiFine" : "Forge";
        mock.view.optifine.mode = mock.view.mode;
        mock.view.optifine.required = mock.view.mode === "forge-optifine";
        mock.view.optifine.installed = mock.view.mode === "forge-optifine";
        mock.view.optifine.detail =
          mock.view.mode === "forge-optifine" ? "OptiFine M5 is installed and verified" : "";
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetWindow":
        mock.view.windowWidth = Number(args[0]) || 0;
        mock.view.windowHeight = Number(args[1]) || 0;
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetJVMArgs":
        mock.view.jvmArgs = args[0] || "";
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SetAnimations":
        mock.view.animations = !!args[0];
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "OpenOptiFinePage":
        return Promise.resolve(null);
      case "PickOptiFineFile":
        mock.view.optifine.installed = true;
        mock.view.optifine.required = true;
        mock.view.optifine.detail = "OptiFine M5 is installed and verified";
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
      case "PrepareProfile":
        mock.view.profile.prepared = true;
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "RemoveProfile":
        mock.view.profile.prepared = false;
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "ServersAdd": {
        const address = (args[1] || "").trim();
        if (!address) return Promise.reject(new Error("servers: an address is required"));
        mock.view.servers = mock.view.servers.concat([
          {
            id: address,
            name: (args[0] || "").trim() || address,
            address,
            checked: false,
            online: false,
            players: 0,
            max: 0,
            version: "",
            motd: "",
            latencyMs: 0,
            error: "",
            checkedAt: "",
          },
        ]);
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      }
      case "ServersRemove":
        mock.view.servers = mock.view.servers.filter((entry) => entry.id !== args[0]);
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "ServersRefresh":
        mock.view.servers = mock.view.servers.map((entry) => ({
          ...entry,
          checked: true,
          checkedAt: new Date().toISOString(),
        }));
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SkinsConnect": {
        const skins = mock.view.skins;
        skins.status = "waiting";
        skins.linked = false;
        skins.code = "NBL-MOCK-2345";
        skins.url = "nebula.example/link?code=NBL-MOCK-2345";
        emitMock("launcher:skins", skins);
        emitMock("launcher:state", mock.view);
        setTimeout(() => {
          if (skins.status !== "waiting") return;
          skins.status = "linked";
          skins.linked = true;
          skins.code = "";
          skins.url = "";
          emitMock("launcher:skins", skins);
          emitMock("launcher:state", mock.view);
        }, 3000);
        return Promise.resolve(mock.view);
      }
      case "SkinsCancel":
        mock.view.skins.status = "idle";
        mock.view.skins.code = "";
        mock.view.skins.url = "";
        emitMock("launcher:skins", mock.view.skins);
        return Promise.resolve(mock.view);
      case "SkinsDisconnect":
        mock.view.skins = {
          configured: true,
          linked: false,
          status: "idle",
          uuid: "",
          name: "",
          model: "",
          skin: null,
          history: [],
          code: "",
          url: "",
          detail: "",
        };
        emitMock("launcher:skins", mock.view.skins);
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      case "SkinsRefresh":
        emitMock("launcher:skins", mock.view.skins);
        return Promise.resolve(mock.view);
      case "UploadSkin": {
        const skins = mock.view.skins;
        skins.model = args[0] === "slim" ? "slim" : "classic";
        skins.skin = {
          preview: args[1],
          sha256: "cc33dd44ee55",
          model: skins.model,
          width: 64,
          height: 64,
          updatedAt: new Date().toISOString(),
          current: true,
        };
        skins.history = [skins.skin].concat(skins.history || []);
        emitMock("launcher:skins", skins);
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
      }
      case "DeleteSkin":
        mock.view.skins.skin = null;
        emitMock("launcher:skins", mock.view.skins);
        emitMock("launcher:state", mock.view);
        return Promise.resolve(mock.view);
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
