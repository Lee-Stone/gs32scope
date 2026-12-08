#ifndef PARAM_TABLE_H
#define PARAM_TABLE_H
/*
 * ParamTableWidget - 电机调参用的参数表
 *
 * 行 = 一个可写变量: 名称 / 当前值(只读) / 目标值(可编辑) / 单位。
 * 按分组显示(速度环 / 电流环 / 限幅 …)。
 *
 * 工程值换算: 显示 = 原始值 * scale + offset, 写入时反算回原始值。
 * 写入语义与全局一致: fire-and-forget, 不弹确认、不做回读校验。
 */
#include <QPair>
#include <QString>
#include <QVector>
#include <QWidget>

class QSettings;
class QTreeWidget;
class QTreeWidgetItem;
class MonitorModel;

struct ParamRow {
    QString path;                       /* 变量全路径(必须在 MonitorModel 里存在) */
    QString group = QStringLiteral("参数");
    QString label;                      /* 显示名, 空则取 path 末段 */
    QString unit;
    double  scale = 1.0;                /* 工程值 = 原始 * scale + offset */
    double  offset = 0.0;
    double  minV = 0.0;                 /* minV == maxV 表示不限量程 */
    double  maxV = 0.0;
    double  targetEng = 0.0;            /* 上一次填写的目标值(工程值), 重启后保留 */
    double  step = 0.1;
    int     decimals = 3;
};

class ParamTableWidget : public QWidget {
    Q_OBJECT
public:
    explicit ParamTableWidget(QWidget* parent = nullptr);

    void setMonitorModel(MonitorModel* m);
    void refresh();                                  /* 刷新"当前值"列 */
    void saveState(QSettings& s) const;
    void restoreState(QSettings& s);
    bool addParamInteractive(const QString& preselectPath = QString());
    int  rowCount() const { return rows_.size(); }
    void clearAll() { rows_.clear(); rebuild(); }
    /* 写入全部时用: (path, 原始值) —— 目标值按工程值换算后得到 */
    QVector<QPair<QString, double>> targetWrites() const;

signals:
    void writeRequested(const QString& path, double rawValue);
    void writeAllRequested();

protected:
    void contextMenuEvent(QContextMenuEvent* e) override;

private:
    void rebuild();
    void applyRow(int rowIdx);
    void commitRow(int rowIdx, double engValue);
    void editRow(int rowIdx);
    void removeRow(int rowIdx);
    void onItemChanged(QTreeWidgetItem* item, int column);
    void showMenu(const QPoint& globalPos);
    double toRaw(const ParamRow& r, double eng) const { return (eng - r.offset) / (r.scale != 0.0 ? r.scale : 1.0); }
    double toEng(const ParamRow& r, double raw) const { return raw * r.scale + r.offset; }

    MonitorModel* model_ = nullptr;
    QTreeWidget* tree_ = nullptr;
    QVector<ParamRow> rows_;
    QVector<QTreeWidgetItem*> items_;   /* 与 rows_ 一一对应, 组行不在此表 */
    bool updating_ = false;
};

#endif /* PARAM_TABLE_H */