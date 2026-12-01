#pragma once

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QVector>

#include "data/privatefile.h"

namespace album {

// private_file 表访问层。所有方法都在主线程调用。
class PrivateFileDao {
public:
    explicit PrivateFileDao(const QSqlDatabase &db) : m_db(db) {}

    bool insert(PrivateFile &file, QString *error = nullptr);
    bool updateOriginName(int id, const QString &originName);
    bool updateDir(int id, const QString &dir);
    bool updateFileStats(int id, qint64 size, qint64 mtime);
    bool updateMeta(int id, int durationMs, int width, int height, bool hasThumb);
    bool updateMissing(int id, bool missing);
    bool setStatus(int id, int status, qint64 deletedAt);
    bool remove(int id);

    QVector<PrivateFile> fetch(int type, int status);
    QVector<PrivateFile> fetchAll();
    PrivateFile fetchById(int id, bool *ok = nullptr);

    bool containsBlob(const QString &blobName);
    int count(int type, int status) const;
    qint64 totalSize(int type, int status) const;

private:
    PrivateFile readRow(QSqlQuery &q) const;

    QSqlDatabase m_db;
};

} // namespace album
