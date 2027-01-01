#include "ui_text.h"

#ifdef __PROSPERO__
int sceSystemServiceParamGetInt(int param_id, int *value);
#define SYSTEM_PARAM_LANG 1
#endif

enum { LANG_EN, LANG_PT, LANG_ES, LANG_FR, LANG_DE, LANG_RU, LANG_JA, LANG_COUNT };

/* The same languages as OmniPad */
static const char *const k_codes[LANG_COUNT] = { "en", "pt", "es", "fr", "de", "ru", "ja" };

static const char *const k_text[LANG_COUNT][UI_COUNT] = {
    [LANG_EN] = {
        [UI_RUNNING] = "Relay PS5 %s running. Open it in the Media tab",
        [UI_RUNNING_IP] = "Relay PS5 %s running. Media tab, or http://%s:%d on your phone or PC",
        [UI_DL_STARTED] = "Downloading %s",
        [UI_DL_DONE] = "Download finished: %s",
        [UI_DL_FAILED] = "Download failed: %s. See why on the page",
        [UI_EXTRACT_DONE] = "Extraction finished: %s",
        [UI_EXTRACT_FAILED] = "Extraction failed: %s. See why on the page",
        [UI_PKG_DONE] = "Installed: %s",
        [UI_PKG_FAILED] = "Installation failed: %s. See why on the page",
        [UI_CATCH_ADDED] = "Link found: %s. It is in the downloads",
        [UI_TOR_DONE] = "Torrent finished: %s",
        [UI_TOR_FAILED] = "Torrent failed: %s. See why on the page",
        [UI_UPDATING] = "Updating Relay PS5 to %s",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s is downloaded. Send /data/relay-ps5/update/Relay PS5.elf with your loader",
        [UI_STOPPED] = "Relay PS5 stopped",
        [UI_CRASH] = "Relay PS5 stopped by an error (signal %d). Log: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox is processing %s (may take a few minutes)",
        [UI_RD_PROCESSING] = "Real-Debrid is processing %s (may take a few minutes)",
        [UI_AD_PROCESSING] = "AllDebrid is processing %s (may take a few minutes)",
        [UI_ES_DONE] = "Easy Setup finished — all items installed!",
        [UI_ES_PAUSED] = "Easy Setup paused on %s: %s",
        [UI_DLC_SKIPPED] = "DLC already installed (skipped): %s",
        [UI_REST_SOON] = "Downloads finished. Rest mode in 2 minutes. Open Relay PS5 to stay on",
        [UI_REST_GAME] = "The PS5 stays on: a game is open",
        [UI_REST_NOT] = "Relay could not put the PS5 in rest mode, so it stays on",
    },
    [LANG_PT] = {
        [UI_RUNNING] = "Relay PS5 %s ativo. Abra pela aba Mídia",
        [UI_RUNNING_IP] = "Relay PS5 %s ativo. Aba Mídia, ou http://%s:%d no celular ou PC",
        [UI_DL_STARTED] = "Baixando %s",
        [UI_DL_DONE] = "Download concluído: %s",
        [UI_DL_FAILED] = "Download falhou: %s. Veja o motivo na página",
        [UI_EXTRACT_DONE] = "Extração concluída: %s",
        [UI_EXTRACT_FAILED] = "Extração falhou: %s. Veja o motivo na página",
        [UI_PKG_DONE] = "Instalado: %s",
        [UI_PKG_FAILED] = "Instalação falhou: %s. Veja o motivo na página",
        [UI_CATCH_ADDED] = "Link encontrado: %s. Já está nos downloads",
        [UI_TOR_DONE] = "Torrent concluído: %s",
        [UI_TOR_FAILED] = "O torrent falhou: %s. Veja o motivo na página",
        [UI_UPDATING] = "Atualizando o Relay PS5 para %s",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s baixado. Envie /data/relay-ps5/update/Relay PS5.elf pelo seu loader",
        [UI_STOPPED] = "Relay PS5 parou",
        [UI_CRASH] = "Relay PS5 parou por um erro (sinal %d). Log: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox está processando %s (pode levar alguns minutos)",
        [UI_RD_PROCESSING] = "Real-Debrid está processando %s (pode levar alguns minutos)",
        [UI_AD_PROCESSING] = "AllDebrid está processando %s (pode levar alguns minutos)",
        [UI_ES_DONE] = "Easy Setup concluído — todos os itens instalados!",
        [UI_ES_PAUSED] = "Easy Setup pausado em %s: %s",
        [UI_DLC_SKIPPED] = "DLC já instalada (pulada): %s",
        [UI_REST_SOON] = "Downloads concluídos. Modo de repouso em 2 minutos. Abra o Relay PS5 para manter ligado",
        [UI_REST_GAME] = "O PS5 continua ligado: há um jogo aberto",
        [UI_REST_NOT] = "O Relay não conseguiu ativar o modo de repouso. O PS5 continua ligado",
    },
    [LANG_ES] = {
        [UI_RUNNING] = "Relay PS5 %s activo. Ábrelo en la pestaña Multimedia",
        [UI_RUNNING_IP] = "Relay PS5 %s activo. Pestaña Multimedia, o http://%s:%d en el móvil o PC",
        [UI_DL_STARTED] = "Descargando %s",
        [UI_DL_DONE] = "Descarga terminada: %s",
        [UI_DL_FAILED] = "La descarga falló: %s. Mira el motivo en la página",
        [UI_EXTRACT_DONE] = "Extracción terminada: %s",
        [UI_EXTRACT_FAILED] = "La extracción falló: %s. Mira el motivo en la página",
        [UI_PKG_DONE] = "Instalado: %s",
        [UI_PKG_FAILED] = "La instalación falló: %s. Mira el motivo en la página",
        [UI_CATCH_ADDED] = "Enlace encontrado: %s. Ya está en las descargas",
        [UI_TOR_DONE] = "Torrent terminado: %s",
        [UI_TOR_FAILED] = "El torrent falló: %s. Mira el motivo en la página",
        [UI_UPDATING] = "Actualizando Relay PS5 a %s",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s descargado. Envía /data/relay-ps5/update/Relay PS5.elf con tu loader",
        [UI_STOPPED] = "Relay PS5 se detuvo",
        [UI_CRASH] = "Relay PS5 se detuvo por un error (señal %d). Log: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox está procesando %s (puede tardar unos minutos)",
        [UI_RD_PROCESSING] = "Real-Debrid está procesando %s (puede tardar unos minutos)",
        [UI_AD_PROCESSING] = "AllDebrid está procesando %s (puede tardar unos minutos)",
        [UI_ES_DONE] = "Easy Setup completado — ¡todos los elementos instalados!",
        [UI_ES_PAUSED] = "Easy Setup pausado en %s: %s",
        [UI_DLC_SKIPPED] = "DLC ya instalado (omitido): %s",
        [UI_REST_SOON] = "Descargas terminadas. Modo de reposo en 2 minutos. Abre Relay PS5 para mantenerla encendida",
        [UI_REST_GAME] = "La PS5 sigue encendida: hay un juego abierto",
        [UI_REST_NOT] = "Relay no pudo poner la PS5 en modo de reposo. Sigue encendida",
    },
    [LANG_FR] = {
        [UI_RUNNING] = "Relay PS5 %s actif. Ouvrez-le dans l'onglet Multimédia",
        [UI_RUNNING_IP] = "Relay PS5 %s actif. Onglet Multimédia, ou http://%s:%d sur le téléphone ou le PC",
        [UI_DL_STARTED] = "Téléchargement de %s",
        [UI_DL_DONE] = "Téléchargement terminé : %s",
        [UI_DL_FAILED] = "Échec du téléchargement : %s. Voir la raison sur la page",
        [UI_EXTRACT_DONE] = "Extraction terminée : %s",
        [UI_EXTRACT_FAILED] = "Échec de l'extraction : %s. Voir la raison sur la page",
        [UI_PKG_DONE] = "Installé : %s",
        [UI_PKG_FAILED] = "Échec de l'installation : %s. Voir la raison sur la page",
        [UI_CATCH_ADDED] = "Lien trouvé : %s. Il est dans les téléchargements",
        [UI_TOR_DONE] = "Torrent terminé : %s",
        [UI_TOR_FAILED] = "Le torrent a échoué : %s. Voyez pourquoi sur la page",
        [UI_UPDATING] = "Mise à jour de Relay PS5 vers %s",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s est téléchargé. Envoyez /data/relay-ps5/update/Relay PS5.elf avec votre loader",
        [UI_STOPPED] = "Relay PS5 s'est arrêté",
        [UI_CRASH] = "Relay PS5 s'est arrêté sur une erreur (signal %d). Log : /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox traite %s (cela peut prendre quelques minutes)",
        [UI_RD_PROCESSING] = "Real-Debrid traite %s (cela peut prendre quelques minutes)",
        [UI_AD_PROCESSING] = "AllDebrid traite %s (cela peut prendre quelques minutes)",
        [UI_ES_DONE] = "Easy Setup terminé — tout est installé !",
        [UI_ES_PAUSED] = "Easy Setup en pause sur %s : %s",
        [UI_DLC_SKIPPED] = "DLC déjà installé (ignoré) : %s",
        [UI_REST_SOON] = "Téléchargements terminés. Mode repos dans 2 minutes. Ouvrez Relay PS5 pour rester allumé",
        [UI_REST_GAME] = "La PS5 reste allumée : un jeu est ouvert",
        [UI_REST_NOT] = "Relay n'a pas pu activer le mode repos. La PS5 reste allumée",
    },
    [LANG_DE] = {
        [UI_RUNNING] = "Relay PS5 %s läuft. Öffne ihn im Medien-Tab",
        [UI_RUNNING_IP] = "Relay PS5 %s läuft. Medien-Tab oder http://%s:%d am Handy oder PC",
        [UI_DL_STARTED] = "Lade %s herunter",
        [UI_DL_DONE] = "Download fertig: %s",
        [UI_DL_FAILED] = "Download fehlgeschlagen: %s. Den Grund zeigt die Seite",
        [UI_EXTRACT_DONE] = "Entpacken fertig: %s",
        [UI_EXTRACT_FAILED] = "Entpacken fehlgeschlagen: %s. Den Grund zeigt die Seite",
        [UI_PKG_DONE] = "Installiert: %s",
        [UI_PKG_FAILED] = "Installation fehlgeschlagen: %s. Den Grund zeigt die Seite",
        [UI_CATCH_ADDED] = "Link gefunden: %s. Er ist bei den Downloads",
        [UI_TOR_DONE] = "Torrent fertig: %s",
        [UI_TOR_FAILED] = "Torrent fehlgeschlagen: %s. Den Grund zeigt die Seite",
        [UI_UPDATING] = "Relay PS5 wird auf %s aktualisiert",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s ist heruntergeladen. Sende /data/relay-ps5/update/Relay PS5.elf mit deinem Loader",
        [UI_STOPPED] = "Relay PS5 wurde beendet",
        [UI_CRASH] = "Relay PS5 wurde durch einen Fehler beendet (Signal %d). Log: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox verarbeitet %s (kann einige Minuten dauern)",
        [UI_RD_PROCESSING] = "Real-Debrid verarbeitet %s (kann einige Minuten dauern)",
        [UI_AD_PROCESSING] = "AllDebrid verarbeitet %s (kann einige Minuten dauern)",
        [UI_ES_DONE] = "Easy Setup fertig — alle Inhalte installiert!",
        [UI_ES_PAUSED] = "Easy Setup pausiert bei %s: %s",
        [UI_DLC_SKIPPED] = "DLC bereits installiert (übersprungen): %s",
        [UI_REST_SOON] = "Downloads fertig. Ruhemodus in 2 Minuten. Öffne Relay PS5, um die PS5 anzulassen",
        [UI_REST_GAME] = "Die PS5 bleibt an: Ein Spiel ist geöffnet",
        [UI_REST_NOT] = "Relay konnte den Ruhemodus nicht starten. Die PS5 bleibt an",
    },
    [LANG_RU] = {
        [UI_RUNNING] = "Relay PS5 %s запущен. Откройте его на вкладке «Медиа»",
        [UI_RUNNING_IP] = "Relay PS5 %s запущен. Вкладка «Медиа» или http://%s:%d на телефоне или ПК",
        [UI_DL_STARTED] = "Загрузка: %s",
        [UI_DL_DONE] = "Загрузка завершена: %s",
        [UI_DL_FAILED] = "Ошибка загрузки: %s. Причина на странице",
        [UI_EXTRACT_DONE] = "Распаковка завершена: %s",
        [UI_EXTRACT_FAILED] = "Ошибка распаковки: %s. Причина на странице",
        [UI_PKG_DONE] = "Установлено: %s",
        [UI_PKG_FAILED] = "Ошибка установки: %s. Причина на странице",
        [UI_CATCH_ADDED] = "Ссылка найдена: %s. Она в загрузках",
        [UI_TOR_DONE] = "Торрент загружен: %s",
        [UI_TOR_FAILED] = "Ошибка торрента: %s. Причина на странице",
        [UI_UPDATING] = "Обновление Relay PS5 до %s",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s загружен. Отправьте /data/relay-ps5/update/Relay PS5.elf через ваш загрузчик",
        [UI_STOPPED] = "Relay PS5 остановлен",
        [UI_CRASH] = "Relay PS5 остановлен из-за ошибки (сигнал %d). Журнал: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox обрабатывает %s (может занять несколько минут)",
        [UI_RD_PROCESSING] = "Real-Debrid обрабатывает %s (может занять несколько минут)",
        [UI_AD_PROCESSING] = "AllDebrid обрабатывает %s (может занять несколько минут)",
        [UI_ES_DONE] = "Easy Setup завершён — всё установлено!",
        [UI_ES_PAUSED] = "Easy Setup приостановлен (%s): %s",
        [UI_DLC_SKIPPED] = "DLC уже установлено (пропущено): %s",
        [UI_REST_SOON] = "Загрузки завершены. Режим покоя через 2 минуты. Откройте Relay PS5, чтобы не выключать PS5",
        [UI_REST_GAME] = "PS5 остаётся включённой: открыта игра",
        [UI_REST_NOT] = "Не удалось включить режим покоя. PS5 остаётся включённой",
    },
    [LANG_JA] = {
        [UI_RUNNING] = "Relay PS5 %s 実行中。メディアタブから開いてください",
        [UI_RUNNING_IP] = "Relay PS5 %s 実行中。メディアタブ、またはスマホやPCで http://%s:%d",
        [UI_DL_STARTED] = "ダウンロード中: %s",
        [UI_DL_DONE] = "ダウンロード完了: %s",
        [UI_DL_FAILED] = "ダウンロード失敗: %s。理由はページで確認してください",
        [UI_EXTRACT_DONE] = "展開完了: %s",
        [UI_EXTRACT_FAILED] = "展開失敗: %s。理由はページで確認してください",
        [UI_PKG_DONE] = "インストール完了: %s",
        [UI_PKG_FAILED] = "インストール失敗: %s。理由はページで確認してください",
        [UI_CATCH_ADDED] = "リンクを見つけました: %s。ダウンロードに追加済みです",
        [UI_TOR_DONE] = "トレントが完了しました: %s",
        [UI_TOR_FAILED] = "トレントが失敗しました: %s。理由はページで確認できます",
        [UI_UPDATING] = "Relay PS5 を %s に更新しています",
        [UI_UPDATE_MANUAL] = "Relay PS5 %s をダウンロードしました。ローダーで /data/relay-ps5/update/Relay PS5.elf を送信してください",
        [UI_STOPPED] = "Relay PS5 を停止しました",
        [UI_CRASH] = "Relay PS5 はエラーで停止しました (シグナル %d)。ログ: /data/relay-ps5/relay-ps5.txt",
        [UI_TB_PROCESSING] = "TorBox が %s を処理中です（数分かかる場合があります）",
        [UI_RD_PROCESSING] = "Real-Debrid が %s を処理中です（数分かかる場合があります）",
        [UI_AD_PROCESSING] = "AllDebrid が %s を処理中です（数分かかる場合があります）",
        [UI_ES_DONE] = "Easy Setup 完了 — すべてインストールしました！",
        [UI_ES_PAUSED] = "Easy Setup 一時停止 (%s): %s",
        [UI_DLC_SKIPPED] = "DLC は既にインストール済み（スキップ）: %s",
        [UI_REST_SOON] = "ダウンロードが完了しました。2分後にレストモードに入ります。続けるにはRelay PS5を開いてください",
        [UI_REST_GAME] = "ゲームが開いているため、PS5の電源は入ったままです",
        [UI_REST_NOT] = "レストモードにできませんでした。PS5の電源は入ったままです",
    },
};

#ifdef __PROSPERO__
/* The console's language codes, as OmniPad reads them */
static int lang_of_system(int system_lang)
{
    switch (system_lang) {
    case 0: return LANG_JA;
    case 2: case 22: return LANG_FR;  /* France, Canada */
    case 3: case 20: return LANG_ES;  /* Spain, Latin America */
    case 4: return LANG_DE;
    case 7: case 17: return LANG_PT;  /* Portugal, Brazil */
    case 8: return LANG_RU;
    default: return LANG_EN;
    }
}
#endif

static int console_lang(void)
{
    static int lang = -1;
#ifdef __PROSPERO__
    int system_lang;
    if (lang < 0) lang = sceSystemServiceParamGetInt(SYSTEM_PARAM_LANG, &system_lang) == 0 ? lang_of_system(system_lang) : LANG_EN;
#else
    if (lang < 0) lang = LANG_EN;
#endif
    return lang;
}

const char *ui_text(ui_msg_t msg)
{
    return k_text[console_lang()][msg];
}

const char *ui_lang_code(void)
{
    return k_codes[console_lang()];
}
