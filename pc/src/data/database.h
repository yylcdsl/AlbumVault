#pragma once

#include <QSqlDatabase>
#include <QString>

namespace album {

// SQLite 连接管理 + 建表/迁移。
// 单连接、单线程使用（所有 DB 操作都在主线程，量级是千条，够快）。
class Database {
public:
    Database();
    ~Database();

    bool open(const QString &dbFilePath, QString *error);
    void close();
    QSqlDatabase handle() const { return m_db; }
    bool isOpen() const;

private:
    bool ensureSchema(QString *error);

    QSqlDatabase m_db;
    QString m_connectionName;
};

} // namespace album
