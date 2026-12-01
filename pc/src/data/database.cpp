#include "database.h"

#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QUuid>

namespace album {

namespace {
const int kSchemaVersion = 1;
} // namespace

Database::Database()
    : m_connectionName(QStringLiteral("album_%1")
                           .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)))
{
}

Database::~Database()
{
    close();
}

bool Database::isOpen() const
{
    return m_db.isValid() && m_db.isOpen();
}

bool Database::open(const QString &dbFilePath, QString *error)
{
    close();

    QDir().mkpath(QFileInfo(dbFilePath).absolutePath());

    if (!QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE"))) {
        if (error) *error = QStringLiteral("缺少 QSQLITE 驱动");
        return false;
    }

    m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_db.setDatabaseName(dbFilePath);
    if (!m_db.open()) {
        if (error) *error = m_db.lastError().text();
        return false;
    }

    // WAL：进程被强杀时更不容易留下半个事务
    QSqlQuery pragma(m_db);
    pragma.exec(QStringLiteral("PRAGMA journal_mode=WAL"));
    pragma.exec(QStringLiteral("PRAGMA synchronous=NORMAL"));

    if (!ensureSchema(error)) {
        close();
        return false;
    }
    return true;
}

void Database::close()
{
    if (m_db.isValid()) {
        m_db.close();
        m_db = QSqlDatabase();
    }
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool Database::ensureSchema(QString *error)
{
    QSqlQuery q(m_db);

    // 与 Android Room 的 private_file 表对齐并扩展：
    //   name        -> blob_name（改名的容器文件名）
    //   origin_path -> dir（目录独立成列，因为文件就留在原目录）
    //   selected    -> 不进库（UI 态）
    const QString createSql = QStringLiteral(R"(
        CREATE TABLE IF NOT EXISTS private_file (
            id           INTEGER PRIMARY KEY AUTOINCREMENT,
            blob_name    TEXT NOT NULL UNIQUE,
            dir          TEXT NOT NULL,
            type         INTEGER NOT NULL,
            status       INTEGER NOT NULL DEFAULT 1,
            origin_name  TEXT NOT NULL,
            size         INTEGER NOT NULL DEFAULT 0,
            mtime        INTEGER NOT NULL DEFAULT 0,
            duration_ms  INTEGER NOT NULL DEFAULT 0,
            width        INTEGER NOT NULL DEFAULT 0,
            height       INTEGER NOT NULL DEFAULT 0,
            has_thumb    INTEGER NOT NULL DEFAULT 0,
            missing      INTEGER NOT NULL DEFAULT 0,
            created_at   INTEGER NOT NULL DEFAULT 0,
            deleted_at   INTEGER NOT NULL DEFAULT 0
        )
    )");
    if (!q.exec(createSql)) {
        if (error) *error = q.lastError().text();
        return false;
    }

    if (!q.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_type_status ON private_file(type, status)"))) {
        if (error) *error = q.lastError().text();
        return false;
    }
    if (!q.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_dir ON private_file(dir)"))) {
        if (error) *error = q.lastError().text();
        return false;
    }

    q.exec(QStringLiteral("PRAGMA user_version = %1").arg(kSchemaVersion));
    return true;
}

} // namespace album
