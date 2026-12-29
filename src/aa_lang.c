/* aa_lang.c - see aa_lang.h. */
#include "aa_lang.h"

#ifdef QNX_TARGET
#include "qnxmini.h"
#else
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
#endif

typedef struct {
    const char *en, *ru;
} AaWord;

/* Every text the Apps screens show, English -> Russian. Keep conversions (%s, %d, %ld) in the same order. */
static const AaWord RU[] = {
    /* titles, first tile, empty list */
    {"Apps", "Приложения"},
    {"Add apps", "Добавить приложения"},
    {"Home", "Главный экран"},
    {"App Installer", "Установщик приложений"},
    {"New apps and updates", "Новые приложения и обновления"},
    {"Connect", "Подключить"},
    {"Link this car to nbte.online", "Привязать автомобиль к nbte.online"},
    {"Settings", "Настройки"},
    {"Pairing, devices, status", "Привязка, устройства, состояние"},
    {"No apps installed yet", "Приложения ещё не установлены"},
    {"No community apps for this car yet", "Для этого автомобиля пока нет приложений сообщества"},
    {"Connect this car to your nbte.online account first", "Сначала привяжите автомобиль к аккаунту nbte.online"},
    {"No internet: the apps come from your nbte.online account",
     "Нет интернета: приложения приходят из аккаунта nbte.online"},
    {"No internet: themes come from nbte.online", "Нет интернета: темы приходят с nbte.online"},
    {"No more themes for this car yet", "Для этого автомобиля других тем пока нет"},
    {"Loading the catalog...", "Загрузка каталога..."},
    {"nbte.online apps", "Приложения nbte.online"},
    {"Community apps", "Приложения сообщества"},
    {"Show: ", "Показать: "},
    {"Made and checked by nbte.online", "Сделаны и проверены nbte.online"},
    {"From other developers", "От других разработчиков"},
    /* rows and states */
    {"1 action waiting", "1 действие ждёт"},
    {"%d actions waiting", "Ждут действий: %d"},
    {"Update available", "Есть обновление"},
    {"Update to ", "Обновить до "},
    {"Update ", "Обновить "},
    {"Installed ", "Установлено "},
    {"Get ", "Установить "},
    {"Restart iDrive now", "Перезапустить iDrive"},
    {"Restarting iDrive...", "Перезапуск iDrive..."},
    {"Restart iDrive", "Перезапустить iDrive"},
    {"Restarting...", "Перезапуск..."},
    {"New apps appear after it", "Новые приложения появятся после него"},
    {"New apps appear after the restart; install all you want first",
     "Новые приложения появятся после перезапуска; сначала установите всё нужное"},
    {"not paired", "не привязан"},
    {"connecting...", "подключение..."},
    {"offline", "нет сети"},
    {"on nbte.online", "на nbte.online"},
    /* buttons */
    {"Install", "Установить"},
    {"Open", "Открыть"},
    {"Update", "Обновить"},
    {"Updated", "Обновлено"},
    {"Updating", "Обновление"},
    {"Installing", "Установка"},
    {"Installed", "Установлено"},
    {"Remove", "Удалить"},
    {"Remove: sure?", "Удалить: точно?"},
    {"Back", "Назад"},
    {"Move", "Переместить"},
    {"Show", "Показать"},
    {"Hide", "Скрыть"},
    {"Done", "Готово"},
    {"Size: %s", "Размер: %s"},
    {"small", "малый"},
    {"wide", "широкий"},
    {"big", "большой"},
    /* Connect screen */
    {"Link this car to your account", "Привяжите автомобиль к своему аккаунту"},
    {"On your phone: nbte.online > My cars > Add a car, then type this code",
     "На телефоне: nbte.online > Мои авто > Добавить авто, затем введите этот код"},
    {"Good for ", "Действует "},
    {" s", " с"},
    {"Getting a code from nbte.online...", "Получение кода от nbte.online..."},
    {"Then 6 digits show on the site and here: the same? Press Approve",
     "Затем на сайте и здесь появятся 6 цифр: совпадают? Нажмите Approve"},
    /* deck-qnx statuses */
    {"Asking your account for it...", "Запрос в аккаунт..."},
    {"Busy with another request, try again", "Занято другим запросом, попробуйте ещё раз"},
    {"Removed %s", "%s удалено"},
    {"Removed %s. Restart iDrive (the last item) to finish",
     "%s удалено. Перезапустите iDrive (последний пункт), чтобы закончить"},
    {"Downloading %s", "Загрузка %s"},
    {"Getting %s first (needed)", "Сначала загрузка %s (нужно для работы)"},
    {"Installed %s. It is ready to use", "%s установлен и готов к работе"},
    {"Installed %s. Restart iDrive (the last item) when you are done",
     "%s установлено. Когда закончите, перезапустите iDrive (последний пункт)"},
    {"No answer from your account (is the car online?)", "Нет ответа от аккаунта (автомобиль в сети?)"},
    {"This car is not online: no cloud_host in deck.conf", "Автомобиль не в сети: нет cloud_host в deck.conf"},
    /* Diag card */
    {"Logs now: %d files, %ld KB. nbte.online %s. %s", "Логи сейчас: файлов %d, %ld КБ. nbte.online %s. %s"},
    {"has not read them since the unit started", "не забирал их с запуска блока"},
    {"read them %ld s ago", "забрал их %ld с назад"},
    {"read them %ld min ago", "забрал их %ld мин назад"},
    {"Online.", "В сети."},
    {"Running", "Запущенные"},
    {"Memory and CPU of your apps, stop one", "Память и процессор приложений, остановка"},
    {"Memory, CPU, stop", "Память, процессор, стоп"},
    {"MB", "МБ"},
    {"Stop %s: sure?", "Остановить %s: точно?"},
    {"Free memory: %d MB", "Свободная память: %d МБ"},
    {"Press an app to stop it", "Нажмите на приложение, чтобы остановить его"},
    {"Reading the list...", "Читаю список..."},
    {"Stopped %s. It starts again when you use it, or with iDrive",
     "%s остановлено. Запустится снова, когда вы им воспользуетесь, или вместе с iDrive"},
    {"%s did not stop", "%s не остановилось"},
    {"Offline: they go when the car is online.", "Нет сети: уйдут, когда автомобиль будет в сети."},
};

static int g_ru;

void aa_lang_set(const char *code) { g_ru = code && code[0] == 'r' && code[1] == 'u'; }

const char *aa_lang(void) { return g_ru ? "ru" : "en"; }

int aa_lang_load(void) {
    char code[8] = "";
    int was = g_ru, fd = open(AA_LANG_PATH, O_RDONLY);
    if (fd >= 0) {
        ssize_t n = read(fd, code, sizeof code - 1);
        code[n > 0 ? n : 0] = 0;
        close(fd);
    }
    aa_lang_set(code);
    return g_ru != was;
}

const char *aa_tr(const char *en) {
    if (!g_ru || !en || !en[0]) return en;
    for (unsigned i = 0; i < sizeof RU / sizeof RU[0]; i++)
        if (!strcmp(RU[i].en, en)) return RU[i].ru;
    return en;
}
