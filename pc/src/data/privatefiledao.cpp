#include "privatefiledao.h"

#include <QDateTime>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace album {

namespace {

const char *kSelectColumns =
    "id, blob_name, dir, type, status, origin_name, size, mtime, "
    "duration_ms, width, height, has_thumb, missing, created_at, deleted_at";

} // namespace

PrivateFile PrivateFileDao::readRow(QSqlQuery &q) const
{
    PrivateFile f;
    f.id         = q.value(0).toInt();
    f.blobName   = q.value(1).toString();
    f.dir        = q.value(2).toString();
    f.type       = q.value(3).toInt();
    f.status     = q.value(4).toInt();
    f.originName = q.value(5).toString();
    f.size       = q.value(6).toLongLong();
    f.mtime      = q.value(7).toLongLong();
    f.durationMs = q.value(8).toInt();
    f.width      = q.value(9).toInt();
    f.height     = q.value(10).toInt();
    f.hasThumb   = q.value(11).toInt() != 0;
    f.missing    = q.value(12).toInt() != 0;
    f.createdAt  = q.value(13).toLongLong();
    f.deletedAt  = q.value(14).toLongLong();
    return f;
}

bool PrivateFileDao::insert(PrivateFile &file, QString *error)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "INSERT INTO private_file "
        "(blob_name, dir, type, status, origin_name, size, mtime, duration_ms, width, height, "
        " has_thumb, missing, created_at, deleted_at) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    q.addBindValue(file.blobName);
    q.addBindValue(file.dir);
    q.addBindValue(file.type);
    q.addBindValue(file.status);
    q.addBindValue(file.originName);
    q.addBindValue(file.size);
    q.addBindValue(file.mtime);
    q.addBindValue(file.durationMs);
    q.addBindValue(file.width);
    q.addBindValue(file.height);
    q.addBindValue(file.hasThumb ? 1 : 0);
    q.addBindValue(file.missing ? 1 : 0);
    q.addBindValue(file.createdAt > 0 ? file.createdAt
                                      : QDateTime::currentMSecsSinceEpoch());
    q.addBindValue(file.deletedAt);

    if (!q.exec()) {
        if (error) *error = q.lastError().text();
        return false;
    }
    file.id = q.lastInsertId().toInt();
    return true;
}

bool PrivateFileDao::updateOriginName(int id, const QString &originName)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE private_file SET origin_name=? WHERE id=?"));
    q.addBindValue(originName);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::updateDir(int id, const QString &dir)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE private_file SET dir=? WHERE id=?"));
    q.addBindValue(dir);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::updateFileStats(int id, qint64 size, qint64 mtime)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE private_file SET size=?, mtime=? WHERE id=?"));
    q.addBindValue(size);
    q.addBindValue(mtime);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::updateMeta(int id, int durationMs, int width, int height, bool hasThumb)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral(
        "UPDATE private_file SET duration_ms=?, width=?, height=?, has_thumb=? WHERE id=?"));
    q.addBindValue(durationMs);
    q.addBindValue(width);
    q.addBindValue(height);
    q.addBindValue(hasThumb ? 1 : 0);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::updateMissing(int id, bool missing)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE private_file SET missing=? WHERE id=?"));
    q.addBindValue(missing ? 1 : 0);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::setStatus(int id, int status, qint64 deletedAt)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("UPDATE private_file SET status=?, deleted_at=? WHERE id=?"));
    q.addBindValue(status);
    q.addBindValue(deletedAt);
    q.addBindValue(id);
    return q.exec();
}

bool PrivateFileDao::remove(int id)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("DELETE FROM private_file WHERE id=?"));
    q.addBindValue(id);
    return q.exec();
}

QVector<PrivateFile> PrivateFileDao::fetch(int type, int status)
{
    QVector<PrivateFile> out;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT %1 FROM private_file "
                             "WHERE type=? AND status=? "
                             "ORDER BY created_at DESC, id DESC")
                  .arg(QString::fromLatin1(kSelectColumns)));
    q.addBindValue(type);
    q.addBindValue(status);
    if (!q.exec())
        return out;
    while (q.next())
        out.push_back(readRow(q));
    return out;
}

QVector<PrivateFile> PrivateFileDao::fetchAll()
{
    QVector<PrivateFile> out;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SELECT %1 FROM private_file")
                    .arg(QString::fromLatin1(kSelectColumns))))
        return out;
    while (q.next())
        out.push_back(readRow(q));
    return out;
}

PrivateFile PrivateFileDao::fetchById(int id, bool *ok)
{
    if (ok) *ok = false;
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT %1 FROM private_file WHERE id=?")
                  .arg(QString::fromLatin1(kSelectColumns)));
    q.addBindValue(id);
    if (!q.exec() || !q.next())
        return PrivateFile();
    if (ok) *ok = true;
    return readRow(q);
}

bool PrivateFileDao::containsBlob(const QString &blobName)
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT 1 FROM private_file WHERE blob_name=? LIMIT 1"));
    q.addBindValue(blobName);
    return q.exec() && q.next();
}

int PrivateFileDao::count(int type, int status) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT COUNT(*) FROM private_file WHERE type=? AND status=?"));
    q.addBindValue(type);
    q.addBindValue(status);
    if (q.exec() && q.next())
        return q.value(0).toInt();
    return 0;
}

qint64 PrivateFileDao::totalSize(int type, int status) const
{
    QSqlQuery q(m_db);
    q.prepare(QStringLiteral("SELECT COALESCE(SUM(size),0) FROM private_file "
                             "WHERE type=? AND status=?"));
    q.addBindValue(type);
    q.addBindValue(status);
    if (q.exec() && q.next())
        return q.value(0).toLongLong();
    return 0;
}

} // namespace album
