// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1223): see PerformanceWords.h.

#include "moho/render/PerformanceWords.h"

#include <algorithm>
#include <cctype>

namespace moho::perfpanel
{
  namespace
  {
    // The labels of the rows: the first column of the large window is as wide as the widest of them, so each language
    // says them in at most 17 letters.
    // clang-format off
    constexpr Word kLabels[] = {
    {"1% low",
     {"1% низ.", "1% niedrig", "1% bas", "1% najniższe", "1% bajo", "1% minimo", "1% nejnižší", "1% 低帧", "1% 低幀", "하위 1%", "1% төмен"}},
    {"Displayed FPS",
     {"FPS на экране", "Gezeigte FPS", "FPS affichés", "FPS na ekranie", "FPS mostrados", "FPS mostrati", "Zobrazené FPS", "显示 FPS", "顯示 FPS", "표시된 FPS", "Экрандағы FPS"}},
    {"Sim speed",
     {"Скорость игры", "Spieltempo", "Vitesse du jeu", "Tempo gry", "Vel. del juego", "Vel. di gioco", "Rychlost hry", "游戏速度", "遊戲速度", "게임 속도", "Ойын жылдамдығы"}},
    {"Ended at",
     {"В конце", "Am Ende", "À la fin", "Na końcu", "Al final", "Alla fine", "Na konci", "结束时", "結束時", "종료 시", "Соңында"}},
    {"Paused at",
     {"На паузе", "In der Pause", "En pause", "W pauzie", "En pausa", "In pausa", "V pauze", "暂停时", "暫停時", "일시 정지", "Кідірісте"}},
    {"Limited by",
     {"Предел", "Grenze", "Limité par", "Ogranicza", "Límite", "Limite", "Omezuje", "受限于", "受限於", "제한 요인", "Шектейтін"}},
    {"Reason",
     {"Причина", "Grund", "Raison", "Powód", "Motivo", "Motivo", "Důvod", "原因", "原因", "이유", "Себебі"}},
    {"Without it",
     {"Без него", "Ohne sie", "Sans cela", "Bez tego", "Sin ello", "Senza", "Bez toho", "若无此限", "若無此限", "제한 없으면", "Онсыз"}},
    {"Frame time",
     {"Время кадра", "Bildzeit", "Temps d'image", "Czas klatki", "Tiempo de imagen", "Tempo per frame", "Čas snímku", "帧时间", "幀時間", "프레임 시간", "Кадр уақыты"}},
    {"Resolution",
     {"Разрешение", "Auflösung", "Résolution", "Rozdzielczość", "Resolución", "Risoluzione", "Rozlišení", "分辨率", "解析度", "해상도", "Ажыратымдылық"}},
    {"3D resolution",
     {"Разрешение 3D", "3D-Auflösung", "Résolution 3D", "Rozdzielczość 3D", "Resolución 3D", "Risoluzione 3D", "Rozlišení 3D", "3D 分辨率", "3D 解析度", "3D 해상도", "3D ажыратымд."}},
    {"Draw calls",
     {"Вызовы отрисовки", "Zeichenaufrufe", "Appels de dessin", "Wywołania rys.", "Llamadas dibujo", "Chiamate disegno", "Volání kreslení", "绘制调用", "繪製呼叫", "드로우 콜", "Салу шақырулары"}},
    {"Triangles",
     {"Треугольники", "Dreiecke", "Triangles", "Trójkąty", "Triángulos", "Triangoli", "Trojúhelníky", "三角形", "三角形", "삼각형", "Үшбұрыштар"}},
    {"Renderer",
     {"Графика", "Renderer", "Moteur de rendu", "Renderer", "Renderizador", "Renderer", "Renderer", "渲染器", "繪製器", "렌더러", "Рендерер"}},
    {"Vertical sync",
     {"Верт. синхр.", "Vertikale Sync.", "Synchro vert.", "Synch. pionowa", "Sinc. vertical", "Sinc. verticale", "Vert. synchr.", "垂直同步", "垂直同步", "수직 동기화", "Тік синхрондау"}},
    {"This game",
     {"Эта игра", "Dieses Spiel", "Ce jeu", "Ta gra", "Este juego", "Questo gioco", "Tato hra", "本游戏", "本遊戲", "이 게임", "Осы ойын"}},
    {"Other programs",
     {"Другие прогр.", "Andere Progr.", "Autres progr.", "Inne programy", "Otros programas", "Altri programmi", "Jiné programy", "其他程序", "其他程式", "다른 프로그램", "Басқа бағд."}},
    {"All programs",
     {"Все программы", "Alle Programme", "Tous les progr.", "Wszystkie progr.", "Todos los progr.", "Tutti i progr.", "Všechny progr.", "所有程序", "所有程式", "모든 프로그램", "Барлық бағд."}},
    {"Filled by",
     {"Кем занят", "Belegt durch", "Occupé par", "Zajęty przez", "Ocupado por", "Occupata da", "Vytěžuje", "占用者", "佔用者", "점유", "Толтырған"}},
    {"Longest",
     {"Дольше всего", "Längste", "Plus long", "Najdłuższy", "Más largo", "Più lungo", "Nejdelší", "最长", "最長", "최장", "Ең ұзағы"}},
    {"Work, longest",
     {"Работа, макс.", "Arbeit, längste", "Travail, max.", "Praca, maks.", "Trabajo, máx.", "Lavoro, max.", "Práce, max.", "工作，最长", "工作，最長", "작업, 최장", "Жұмыс, макс."}},
    {"Work",
     {"Работа", "Arbeit", "Travail", "Praca", "Trabajo", "Lavoro", "Práce", "工作", "工作", "작업", "Жұмыс"}},
    {"Wait for limit",
     {"Ждёт предела", "Wartet: Grenze", "Attend : limite", "Czeka: limit", "Espera: límite", "Attesa: limite", "Čeká: limit", "等待上限", "等待上限", "제한 대기", "Шекті күту"}},
    {"Wait for display",
     {"Ждёт дисплей", "Wartet: Anzeige", "Attend : écran", "Czeka: ekran", "Espera: pantalla", "Attesa: schermo", "Čeká: obrazovka", "等待显示器", "等待顯示器", "화면 대기", "Дисплейді күту"}},
    {"Wait for GPU",
     {"Ждёт GPU", "Wartet: GPU", "Attend : GPU", "Czeka: GPU", "Espera: GPU", "Attesa: GPU", "Čeká: GPU", "等待 GPU", "等待 GPU", "GPU 대기", "GPU-ны күту"}},
    {"Last 10 s",
     {"За 10 с", "Letzte 10 s", "10 dernières s", "Ostatnie 10 s", "Últimos 10 s", "Ultimi 10 s", "Posledních 10 s", "最近 10 秒", "最近 10 秒", "최근 10초", "Соңғы 10 с"}},
    {"Tick",
     {"Шаг", "Schritt", "Étape", "Krok", "Paso", "Passo", "Krok", "步", "步", "틱", "Қадам"}},
    {"Late steps",
     {"Поздние шаги", "Späte Schritte", "Étapes tardives", "Spóźnione kroki", "Pasos tardíos", "Passi in ritardo", "Pozdní kroky", "迟到步数", "遲到步數", "늦은 스텝", "Кешіккен қадам"}},
    {"Guessed steps",
     {"Угаданные шаги", "Geratene Schr.", "Étapes devinées", "Zgadnięte kroki", "Pasos supuestos", "Passi stimati", "Odhadnuté kroky", "推测步数", "推測步數", "추정 스텝", "Болжанған қадам"}},
    {"Missing steps",
     {"Нет шагов", "Fehlende Schr.", "Étapes manquées", "Brakujące kroki", "Pasos ausentes", "Passi mancanti", "Chybějící kroky", "缺失步数", "缺失步數", "누락 스텝", "Жоқ қадамдар"}},
    {"Catch-ups",
     {"Догонял", "Aufgeholt", "Rattrapages", "Nadrabianie", "Recuperaciones", "Recuperi", "Dohánění", "追赶次数", "追趕次數", "따라잡기", "Қуып жету"}},
    {"Prediction",
     {"Предсказание", "Vorhersage", "Prédiction", "Przewidywanie", "Predicción", "Previsione", "Předpověď", "预测", "預測", "예측", "Болжау"}},
    {"Corrections",
     {"Поправки", "Korrekturen", "Corrections", "Poprawki", "Correcciones", "Correzioni", "Opravy", "修正", "修正", "보정", "Түзетулер"}},
    {"Connection",
     {"Соединение", "Verbindung", "Connexion", "Połączenie", "Conexión", "Connessione", "Připojení", "连接", "連線", "연결", "Байланыс"}},
    {"Ping",
     {"Пинг", "Ping", "Ping", "Ping", "Ping", "Ping", "Ping", "延迟", "延遲", "핑", "Пинг"}},
    {"Longest ping",
     {"Худший пинг", "Längster Ping", "Ping le + long", "Najdłuższy ping", "Ping más largo", "Ping più lungo", "Nejdelší ping", "最高延迟", "最高延遲", "최대 핑", "Ең ұзақ пинг"}},
    {"Packet loss",
     {"Потери пакетов", "Paketverlust", "Perte de paquets", "Utrata pakietów", "Paquetes perd.", "Pacchetti persi", "Ztráta paketů", "丢包率", "丟包率", "패킷 손실", "Пакет жоғалту"}},
    {"Largest loss",
     {"Худшие потери", "Größter Verlust", "Perte maximale", "Największa utrata", "Mayor pérdida", "Perdita massima", "Největší ztráta", "最高丢包", "最高丟包", "최대 손실", "Ең көп жоғалту"}},
    {"Data",
     {"Данные", "Daten", "Données", "Dane", "Datos", "Dati", "Data", "数据", "資料", "데이터", "Деректер"}},
    {"Reconnects",
     {"Переподкл.", "Neu verbunden", "Reconnexions", "Ponowne poł.", "Reconexiones", "Riconnessioni", "Znovupřipojení", "重连次数", "重連次數", "재연결", "Қайта қосылу"}},
    {"Packets",
     {"Пакеты", "Pakete", "Paquets", "Pakiety", "Paquetes", "Pacchetti", "Pakety", "数据包", "封包", "패킷", "Пакеттер"}},
    {"Resends",
     {"Повторы", "Neu gesendet", "Renvois", "Ponowienia", "Reenvíos", "Reinvii", "Znovu odesláno", "重发", "重發", "재전송", "Қайта жіберу"}},
    {"Steps in hand",
     {"Шагов в запасе", "Schritte voraus", "Étapes en avance", "Kroki w zapasie", "Pasos en reserva", "Passi di riserva", "Kroky v zásobě", "缓冲步数", "緩衝步數", "여유 스텝", "Қордағы қадам"}},
    {"Waits",
     {"Ожидания", "Wartezeiten", "Attentes", "Oczekiwania", "Esperas", "Attese", "Čekání", "等待次数", "等待次數", "대기", "Күтулер"}},
    {"Cores",
     {"Ядра", "Kerne", "Cœurs", "Rdzenie", "Núcleos", "Core", "Jádra", "核心", "核心", "코어", "Ядролар"}},
    {"Performance",
     {"Быстрые", "Schnelle", "Performance", "Wydajne", "Rendimiento", "Prestazioni", "Výkonná", "性能核", "效能核", "성능 코어", "Жылдам"}},
    {"Efficiency",
     {"Экономные", "Sparsame", "Efficacité", "Oszczędne", "Eficiencia", "Efficienza", "Úsporná", "能效核", "節能核", "효율 코어", "Үнемді"}},
    {"Prime",
     {"Главное", "Prime", "Principal", "Główny", "Principal", "Principale", "Hlavní", "超大核", "超大核", "프라임 코어", "Басты"}},
    {"Low power",
     {"Маломощные", "Stromsparend", "Basse conso.", "Niska moc", "Bajo consumo", "Basso consumo", "Nízká spotřeba", "低功耗核", "低功耗核", "저전력 코어", "Аз қуатты"}},
    {"Large cache",
     {"Большой кэш", "Großer Cache", "Grand cache", "Duży cache", "Caché grande", "Cache grande", "Velká cache", "大缓存", "大快取", "대용량 캐시", "Үлкен кэш"}},
    {"entities",
     {"объекты", "Objekte", "objets", "obiekty", "objetos", "oggetti", "objekty", "单位", "單位", "개체", "нысандар"}},
    {"armies",
     {"армии", "Armeen", "armées", "armie", "ejércitos", "armate", "armády", "军队", "軍隊", "군대", "әскерлер"}},
    {"grids",
     {"сетки", "Karten", "grilles", "siatki", "mallas", "griglie", "mřížky", "网格", "網格", "격자", "торлар"}},
    {"poses",
     {"позы", "Posen", "poses", "pozy", "poses", "pose", "pózy", "姿态", "姿態", "자세", "қалыптар"}},
    {"effects",
     {"эффекты", "Effekte", "effets", "efekty", "efectos", "effetti", "efekty", "特效", "特效", "효과", "әсерлер"}},
    {"commands",
     {"приказы", "Befehle", "ordres", "rozkazy", "órdenes", "ordini", "rozkazy", "命令", "命令", "명령", "бұйрықтар"}},
    };

    constexpr Word kOthers[] = {
    // The tabs.
    {"Overview",
     {"Обзор", "Übersicht", "Résumé", "Przegląd", "Resumen", "Panoramica", "Přehled", "概览", "概覽", "개요", "Шолу"}},
    {"Graphics",
     {"Графика", "Grafik", "Graphismes", "Grafika", "Gráficos", "Grafica", "Grafika", "图形", "圖形", "그래픽", "Графика"}},
    {"Simulation",
     {"Симуляция", "Simulation", "Simulation", "Symulacja", "Simulación", "Simulazione", "Simulace", "模拟", "模擬", "시뮬레이션", "Симуляция"}},
    {"Network",
     {"Сеть", "Netzwerk", "Réseau", "Sieć", "Red", "Rete", "Síť", "网络", "網路", "네트워크", "Желі"}},
    // The small window's limits.
    {"FPS limit",
     {"Лимит FPS", "FPS-Limit", "Limite FPS", "Limit FPS", "Límite FPS", "Limite FPS", "Limit FPS", "FPS 上限", "FPS 上限", "FPS 제한", "FPS шегі"}},
    {"V-Sync",
     {"V-Sync", "V-Sync", "V-Sync", "V-Sync", "V-Sync", "V-Sync", "V-Sync", "垂直同步", "垂直同步", "V-Sync", "V-Sync"}},
    // Behind a number.
    {"game {1} cores",
     {"игра: {1} ядра", "Spiel: {1} Kerne", "jeu : {1} cœurs", "gra: {1} rdzenia", "juego: {1} núcleos", "gioco: {1} core", "hra: {1} jádra", "游戏 {1} 核", "遊戲 {1} 核", "게임 {1} 코어", "ойын: {1} ядро"}},
    {"{1} / {2} cores",
     {"{1} из {2} ядер", "{1} / {2} Kerne", "{1} / {2} cœurs", "{1} z {2} rdzeni", "{1} / {2} núcleos", "{1} / {2} core", "{1} z {2} jader", "{1} / {2} 核", "{1} / {2} 核", "{1} / {2} 코어", "{1} / {2} ядро"}},
    {"in 10 s",
     {"за 10 с", "in 10 s", "en 10 s", "w 10 s", "en 10 s", "in 10 s", "za 10 s", "10 秒内", "10 秒內", "10초간", "10 с ішінде"}},
    {"95 % in {1} ms",
     {"95 % за {1} ms", "95 % in {1} ms", "95 % en {1} ms", "95 % w {1} ms", "95 % en {1} ms", "95 % in {1} ms", "95 % za {1} ms", "95 % 在 {1} ms 内", "95 % 在 {1} ms 內", "95 % {1} ms 이내", "95 % {1} ms-те"}},
    {"{1} s waited",
     {"ждали {1} с", "{1} s gewartet", "{1} s d'attente", "czekano {1} s", "{1} s de espera", "{1} s di attesa", "čekáno {1} s", "等待 {1} 秒", "等待 {1} 秒", "{1}초 대기", "{1} с күтті"}},
    {"mean {1}",
     {"средняя {1}", "im Mittel {1}", "moyenne {1}", "średnio {1}", "media {1}", "media {1}", "průměr {1}", "平均 {1}", "平均 {1}", "평균 {1}", "орташа {1}"}},
    {"jitter {1} ms",
     {"джиттер {1} ms", "Jitter {1} ms", "gigue {1} ms", "jitter {1} ms", "variación {1} ms", "jitter {1} ms", "jitter {1} ms", "抖动 {1} ms", "抖動 {1} ms", "지터 {1} ms", "джиттер {1} ms"}},
    {"out {1} /s",
     {"исх. {1} /s", "raus {1} /s", "sortie {1} /s", "wysł. {1} /s", "salida {1} /s", "uscita {1} /s", "odesl. {1} /s", "发出 {1} /s", "送出 {1} /s", "송신 {1} /s", "шығыс {1} /s"}},
    {"copies {1} /s",
     {"копии {1} /s", "Kopien {1} /s", "copies {1} /s", "kopie {1} /s", "copias {1} /s", "copie {1} /s", "kopie {1} /s", "副本 {1} /s", "副本 {1} /s", "사본 {1} /s", "көшірме {1} /s"}},
    {"{1} on the way",
     {"{1} в пути", "{1} unterwegs", "{1} en route", "{1} w drodze", "{1} en camino", "{1} in arrivo", "{1} na cestě", "{1} 在途中", "{1} 在途中", "{1} 전송 중", "{1} жолда"}},
    {"{1} s in all",
     {"всего {1} с", "insgesamt {1} s", "{1} s en tout", "łącznie {1} s", "{1} s en total", "{1} s in tutto", "celkem {1} s", "共 {1} 秒", "共 {1} 秒", "총 {1}초", "барлығы {1} с"}},
    {"{1} % lost",
     {"потеряно {1} %", "{1} % verloren", "{1} % perdus", "utracono {1} %", "{1} % perdidos", "{1} % persi", "ztraceno {1} %", "丢失 {1} %", "遺失 {1} %", "{1} % 손실", "{1} % жоғалды"}},
    {"relay, {1}",
     {"ретранслятор, {1}", "Relay, {1}", "relais, {1}", "przekaźnik, {1}", "relé, {1}", "relay, {1}", "relay, {1}", "中继，{1}", "中繼，{1}", "릴레이, {1}", "релей, {1}"}},
    {"Steam",
     {"Steam", "Steam", "Steam", "Steam", "Steam", "Steam", "Steam", "Steam", "Steam", "Steam", "Steam"}},
    {"Steam, {1}",
     {"Steam, {1}", "Steam, {1}", "Steam, {1}", "Steam, {1}", "Steam, {1}", "Steam, {1}", "Steam, {1}", "Steam，{1}", "Steam，{1}", "Steam, {1}", "Steam, {1}"}},
    {"{1} behind, {2} resends",
     {"отстаёт на {1}, повторов {2}", "{1} zurück, {2} neu gesendet", "{1} en retard, {2} renvois", "{1} w tyle, ponowień {2}", "{1} por detrás, {2} reenvíos", "{1} in ritardo, {2} reinvii", "pozadu {1}, znovu odesláno {2}", "落后 {1}，重发 {2}", "落後 {1}，重發 {2}", "{1} 뒤처짐, 재전송 {2}", "{1} артта, {2} қайта жіберу"}},
    // In place of a number: cut where the window ends, so in at most 33 letters.
    {"On",
     {"Вкл.", "An", "Oui", "Wł.", "Sí", "Sì", "Zap.", "开", "開", "켜짐", "Қосулы"}},
    {"Off",
     {"Выкл.", "Aus", "Non", "Wył.", "No", "No", "Vyp.", "关", "關", "꺼짐", "Өшірулі"}},
    {"Nothing",
     {"Ничем", "Nichts", "Rien", "Nic", "Nada", "Niente", "Nic", "无", "無", "없음", "Ештеңе"}},
    {"This game, all cores",
     {"Эта игра, все ядра", "Dieses Spiel, alle Kerne", "Ce jeu, tous les cœurs", "Ta gra, wszystkie rdzenie", "Este juego, todos los núcleos", "Questo gioco, tutti i core", "Tato hra, všechna jádra", "本游戏，所有核心", "本遊戲，所有核心", "이 게임, 모든 코어", "Осы ойын, барлық ядро"}},
    {"This game, one thread",
     {"Эта игра, один поток", "Dieses Spiel, ein Thread", "Ce jeu, un seul thread", "Ta gra, jeden wątek", "Este juego, un hilo", "Questo gioco, un thread", "Tato hra, jedno vlákno", "本游戏，单线程", "本遊戲，單執行緒", "이 게임, 스레드 하나", "Осы ойын, бір ағын"}},
    {"The game has not begun",
     {"Игра ещё не началась", "Das Spiel läuft noch nicht", "La partie n'a pas commencé", "Gra się nie zaczęła", "La partida no ha empezado", "La partita non è iniziata", "Hra ještě nezačala", "游戏尚未开始", "遊戲尚未開始", "게임이 시작되지 않음", "Ойын әлі басталмады"}},
    {"None: nobody else is in this game",
     {"Нет: в игре никого больше", "Keine: sonst ist niemand im Spiel", "Aucune : personne d'autre ici", "Brak: nikogo więcej w grze", "Ninguna: no hay nadie más", "Nessuna: non c'è nessun altro", "Žádné: nikdo další ve hře není", "无：没有其他玩家", "無：沒有其他玩家", "없음: 다른 플레이어 없음", "Жоқ: ойында басқа ешкім жоқ"}},
    {"Server",
     {"Сервер", "Server", "Serveur", "Serwer", "Servidor", "Server", "Server", "服务器", "伺服器", "서버", "Сервер"}},
    {"Player to player",
     {"Между игроками", "Spieler zu Spieler", "Joueur à joueur", "Gracz z graczem", "Jugador a jugador", "Da giocatore a giocatore", "Hráč s hráčem", "玩家直连", "玩家直連", "플레이어 간 직접", "Ойыншыдан ойыншыға"}},
    {"{1} FPS (frame rate limit)",
     {"{1} FPS (предел частоты)", "{1} FPS (Bildratenlimit)", "{1} FPS (limite d'images)", "{1} FPS (limit klatek)", "{1} FPS (límite de imágenes)", "{1} FPS (limite di frame)", "{1} FPS (limit snímků)", "{1} FPS（帧率上限）", "{1} FPS（幀率上限）", "{1} FPS (프레임 제한)", "{1} FPS (кадр шегі)"}},
    {"About {1} FPS (GPU)",
     {"Около {1} FPS (GPU)", "Etwa {1} FPS (GPU)", "Environ {1} FPS (GPU)", "Około {1} FPS (GPU)", "Unos {1} FPS (GPU)", "Circa {1} FPS (GPU)", "Asi {1} FPS (GPU)", "约 {1} FPS（GPU）", "約 {1} FPS（GPU）", "약 {1} FPS (GPU)", "Шамамен {1} FPS (GPU)"}},
    {"About {1} FPS (CPU)",
     {"Около {1} FPS (CPU)", "Etwa {1} FPS (CPU)", "Environ {1} FPS (CPU)", "Około {1} FPS (CPU)", "Unos {1} FPS (CPU)", "Circa {1} FPS (CPU)", "Asi {1} FPS (CPU)", "约 {1} FPS（CPU）", "約 {1} FPS（CPU）", "약 {1} FPS (CPU)", "Шамамен {1} FPS (CPU)"}},
    {"Frame rate limit",
     {"Предел частоты кадров", "Bildratenbegrenzung", "Limite d'images par seconde", "Limit klatek na sekundę", "Límite de imágenes", "Limite di frame", "Omezení snímků", "帧率上限", "幀率上限", "프레임 속도 제한", "Кадр жиілігінің шегі"}},
    {"Set to {1} FPS",
     {"Задано {1} FPS", "Auf {1} FPS gesetzt", "Réglé sur {1} FPS", "Ustawiono {1} FPS", "Fijado en {1} FPS", "Impostato a {1} FPS", "Nastaveno {1} FPS", "设为 {1} FPS", "設為 {1} FPS", "{1} FPS로 설정됨", "{1} FPS қойылған"}},
    {"The display",
     {"Дисплей", "Der Bildschirm", "L'écran", "Ekran", "La pantalla", "Lo schermo", "Obrazovka", "显示器", "顯示器", "디스플레이", "Дисплей"}},
    {"Waiting {1} of {2} ms",
     {"Ждёт {1} из {2} ms", "Wartet {1} von {2} ms", "Attend {1} sur {2} ms", "Czeka {1} z {2} ms", "Espera {1} de {2} ms", "Attende {1} di {2} ms", "Čeká {1} z {2} ms", "等待 {1} / {2} ms", "等待 {1} / {2} ms", "{2} ms 중 {1} 대기", "{2} ms-тің {1} күтеді"}},
    {"Busy {1} of {2} ms",
     {"Занят {1} из {2} ms", "Arbeitet {1} von {2} ms", "Occupé {1} sur {2} ms", "Zajęty {1} z {2} ms", "Ocupado {1} de {2} ms", "Occupato {1} di {2} ms", "Pracuje {1} z {2} ms", "忙碌 {1} / {2} ms", "忙碌 {1} / {2} ms", "{2} ms 중 {1} 작업", "{2} ms-тің {1} бос емес"}},
    {"CPU waits {1} of {2} ms",
     {"CPU ждёт {1} из {2} ms", "CPU wartet {1} von {2} ms", "Le CPU attend {1} sur {2} ms", "CPU czeka {1} z {2} ms", "La CPU espera {1} de {2} ms", "La CPU attende {1} di {2} ms", "CPU čeká {1} z {2} ms", "CPU 等待 {1} / {2} ms", "CPU 等待 {1} / {2} ms", "CPU {2} ms 중 {1} 대기", "CPU {2} ms-тің {1} күтеді"}},
    {"CPU, main thread",
     {"CPU, главный поток", "CPU, Hauptthread", "CPU, thread principal", "CPU, główny wątek", "CPU, hilo principal", "CPU, thread principale", "CPU, hlavní vlákno", "CPU，主线程", "CPU，主執行緒", "CPU, 메인 스레드", "CPU, негізгі ағын"}},
    {"Other programs use all cores",
     {"Другие программы заняли ядра", "Andere Programme belegen alles", "D'autres programmes l'occupent", "Inne programy zajęły rdzenie", "Otros programas la ocupan", "Altri programmi la occupano", "Jádra zabraly jiné programy", "其他程序占满所有核心", "其他程式佔滿所有核心", "다른 프로그램이 모든 코어 사용", "Басқа бағдарламалар толтырды"}},
    {"Unknown",
     {"Неизвестно", "Unbekannt", "Inconnu", "Nieznane", "Desconocido", "Sconosciuto", "Neznámé", "未知", "未知", "알 수 없음", "Белгісіз"}},
    {"Vulkan and Direct3D 12 tell it",
     {"Знают Vulkan и Direct3D 12", "Vulkan, Direct3D 12 zeigen es", "Vulkan et Direct3D 12 le disent", "Podają Vulkan i Direct3D 12", "Lo dicen Vulkan y Direct3D 12", "Lo dicono Vulkan e Direct3D 12", "Ukáže Vulkan a Direct3D 12", "Vulkan、Direct3D 12 可显示", "Vulkan、Direct3D 12 可顯示", "Vulkan, Direct3D 12에서 표시", "Vulkan, Direct3D 12 көрсетеді"}},
    {"Up to {1} ({2})",
     {"До {1} ({2})", "Bis {1} ({2})", "Jusqu'à {1} ({2})", "Do {1} ({2})", "Hasta {1} ({2})", "Fino a {1} ({2})", "Až {1} ({2})", "最高 {1}（{2}）", "最高 {1}（{2}）", "최대 {1} ({2})", "{1} дейін ({2})"}},
    {"This computer",
     {"Этот компьютер", "Dieser Computer", "Cet ordinateur", "Ten komputer", "Este equipo", "Questo computer", "Tento počítač", "本机", "本機", "이 컴퓨터", "Осы компьютер"}},
    {"this computer",
     {"этот компьютер", "dieser Computer", "cet ordinateur", "ten komputer", "este equipo", "questo computer", "tento počítač", "本机", "本機", "이 컴퓨터", "осы компьютер"}},
    {"Chosen game speed",
     {"Заданная скорость игры", "Gewähltes Spieltempo", "Vitesse de jeu choisie", "Wybrane tempo gry", "Velocidad elegida", "Velocità scelta", "Zvolená rychlost hry", "所选游戏速度", "所選遊戲速度", "선택한 게임 속도", "Таңдалған жылдамдық"}},
    {"Set to {1}",
     {"Задано {1}", "Auf {1} gesetzt", "Réglée sur {1}", "Ustawiono {1}", "Fijada en {1}", "Impostata a {1}", "Nastaveno {1}", "设为 {1}", "設為 {1}", "{1}로 설정됨", "{1} қойылған"}},
    {"Reaches {1} at most",
     {"Даёт не больше {1}", "Schafft höchstens {1}", "Atteint au plus {1}", "Osiąga najwyżej {1}", "Llega a {1} como máximo", "Arriva al massimo a {1}", "Zvládne nejvýš {1}", "最多达到 {1}", "最多達到 {1}", "최대 {1}까지 가능", "Ең көбі {1} жетеді"}},
    {"A step takes {1} ms, {2} are allowed",
     {"Шаг {1} ms, можно {2}", "Schritt: {1} ms, erlaubt {2}", "Une étape : {1} ms, permis {2}", "Krok trwa {1} ms, wolno {2}", "Un paso: {1} ms, máximo {2}", "Un passo: {1} ms, ammessi {2}", "Krok trvá {1} ms, smí {2}", "每步 {1} ms，允许 {2}", "每步 {1} ms，允許 {2}", "스텝 {1} ms, 허용 {2}", "Қадам {1} ms, рұқсаты {2}"}},
    {"Waits for {1}",
     {"Ждёт: {1}", "Wartet auf {1}", "Attend {1}", "Czeka na: {1}", "Espera a {1}", "Attende {1}", "Čeká na: {1}", "等待 {1}", "等待 {1}", "{1} 대기 중", "Күтуде: {1}"}},
    {"Not ready yet",
     {"Ещё не готов", "Noch nicht bereit", "Pas encore prêt", "Jeszcze niegotowy", "Aún no está listo", "Non ancora pronto", "Ještě není připraven", "尚未就绪", "尚未就緒", "아직 준비 안 됨", "Әлі дайын емес"}},
    {"Orders have not arrived",
     {"Приказы не пришли", "Befehle fehlen noch", "Ordres pas encore arrivés", "Rozkazy nie dotarły", "No han llegado las órdenes", "Gli ordini non sono arrivati", "Rozkazy nedorazily", "命令尚未到达", "命令尚未到達", "명령이 도착하지 않음", "Бұйрықтар келмеді"}},
    {"No answer yet",
     {"Ответа ещё нет", "Noch keine Antwort", "Pas encore de réponse", "Brak odpowiedzi", "Aún sin respuesta", "Ancora nessuna risposta", "Zatím bez odpovědi", "尚无应答", "尚無回應", "아직 응답 없음", "Әлі жауап жоқ"}},
    {"Now, {1} s",
     {"Сейчас, {1} с", "Jetzt, {1} s", "Maintenant, {1} s", "Teraz, {1} s", "Ahora, {1} s", "Ora, {1} s", "Teď, {1} s", "现在，{1} 秒", "現在，{1} 秒", "지금, {1}초", "Қазір, {1} с"}},
    {"Now for {1}, {2} s",
     {"Сейчас {1}, {2} с", "Jetzt auf {1}, {2} s", "{1}, depuis {2} s", "Teraz {1}, {2} s", "Ahora a {1}, {2} s", "Ora {1}, {2} s", "Teď {1}, {2} s", "现在等 {1}，{2} 秒", "現在等 {1}，{2} 秒", "지금 {1}, {2}초", "Қазір {1}, {2} с"}},
    };
    // clang-format on

    [[nodiscard]] const Word* Find(
      const std::string_view english
    ) noexcept
    {
      for (const std::span<const Word> words : {Labels(), OtherWords()}) {
        for (const Word& word : words) {
          if (english == word.english) {
            return &word;
          }
        }
      }
      return nullptr;
    }
  } // namespace

  std::span<const Word> Labels() noexcept
  {
    return kLabels;
  }

  std::span<const Word> OtherWords() noexcept
  {
    return kOthers;
  }

  Words::Words(
    const std::string_view language
  ) noexcept
  {
    for (std::size_t index = 0; index < kLanguages.size(); ++index) {
      if (std::ranges::equal(language, kLanguages[index], [](const char given, const char known) {
        return std::tolower(static_cast<unsigned char>(given)) == known;
      })) {
        mColumn = static_cast<int>(index);
      }
    }
  }

  std::string Words::operator()(
    const std::string_view english
  ) const
  {
    const Word* const word = mColumn < 0 ? nullptr : Find(english);
    return word != nullptr ? word->texts[static_cast<std::size_t>(mColumn)] : std::string(english);
  }

  std::string Words::Filled(
    const std::string_view english,
    const std::initializer_list<std::string_view> values
  ) const
  {
    const std::string text = (*this)(english);
    std::string filled;
    for (std::size_t at = 0; at < text.size(); ++at) {
      // "{1}" is the first value. A value is not looked through: a player may be named "{2}".
      if (text[at] == '{' && at + 2 < text.size() && text[at + 2] == '}') {
        const auto index = static_cast<std::size_t>(text[at + 1] - '1');
        if (index < values.size()) {
          filled += values.begin()[index];
          at += 2;
          continue;
        }
      }
      filled += text[at];
    }
    return filled;
  }
} // namespace moho::perfpanel
