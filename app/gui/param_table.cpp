#include "param_table.h"

#include "core/monitor_model.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Col { ColName = 0, ColCur, ColTarget, ColUnit };

/* 目标值列: 用 QDoubleSpinBox 编辑, 按行配置量程/步进/小数位 */
class ParamSpinDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&,
                          const QModelIndex& index) const override {
        auto* tree = qobject_cast<QTreeWidget*>(const_cast<QWidget*>(parent
                        ? parent->parentWidget() : nullptr));
        /* parent 是 viewport 的父; 直接通过模型找 item 更可靠 */
        QTreeWidgetItem* item = nullptr;
        if (auto* tw = qobject_cast<QTreeWidget*>(parentWidget_)) {
            item = tw->itemFromIndex(index);
        }
        (void)tree;

        auto* box = new QDoubleSpinBox(parent);
        box->setKeyboardTracking(false);
        box->setDecimals(item ? item->data(ColTarget, Qt::UserRole + 3).toInt() : 3);
        const double mn = item ? item->data(ColTarget, Qt::UserRole + 1).toDouble() : -1e12;
        const double mx = item ? item->data(ColTarget, Qt::UserRole + 2).toDouble() : 1e12;
        box->setRange(mn, mx);
        box->setSingleStep(item ? item->data(ColTarget, Qt::UserRole + 4).toDouble() : 0.1);
        return box;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QDoubleSpinBox*>(editor))
            box->setValue(index.data(Qt::EditRole).toDouble());
    }

    void setModelData(QWidget* editor, QAbstractItemModel* model,
                      const QModelIndex& index) const override {
        if (auto* box = qobject_cast<QDoubleSpinBox*>(editor)) {
            box->interpretText();
            model->setData(index, box->value(), Qt::EditRole);
        }
    }

    /* 供 createEditor 找到 view(由 ParamTableWidget 设置) */
    void setView(QTreeWidget* v) { parentWidget_ = v; }

private:
    QTreeWidget* parentWidget_ = nullptr;
};

/* 参数属性对话框(新增/编辑共用) */
bool editParamDialog(QWidget* parent, MonitorModel* model, ParamRow* row, bool isNew) {
    QDialog dlg(parent);
    dlg.setWindowTitle(isNew ? QStringLiteral("添加参数") : QStringLiteral("编辑参数"));
    auto* form = new QFormLayout(&dlg);

    QComboBox* varBox = nullptr;
    if (isNew) {
        varBox = new QComboBox(&dlg);
        for (int i = 0; i < model->leafCount(); ++i) {
            const auto& lf = model->leaf(i);
            varBox->addItem(QStringLiteral("%1  (%2)").arg(lf.path).arg(typeName(lf.def.type)),
                            lf.path);
        }
        form->addRow(QStringLiteral("变量"), varBox);
    }

    auto* groupEdit = new QLineEdit(row->group, &dlg);
    auto* labelEdit = new QLineEdit(row->label, &dlg);
    auto* unitEdit  = new QLineEdit(row->unit, &dlg);
    auto* scaleBox  = new QDoubleSpinBox(&dlg);
    auto* offsetBox = new QDoubleSpinBox(&dlg);
    auto* minBox    = new QDoubleSpinBox(&dlg);
    auto* maxBox    = new QDoubleSpinBox(&dlg);
    auto* stepBox   = new QDoubleSpinBox(&dlg);
    auto* decBox    = new QSpinBox(&dlg);

    scaleBox->setRange(-1e9, 1e9);  scaleBox->setDecimals(6); scaleBox->setValue(row->scale);
    offsetBox->setRange(-1e9, 1e9); offsetBox->setDecimals(6); offsetBox->setValue(row->offset);
    minBox->setRange(-1e9, 1e9);    minBox->setDecimals(6);    minBox->setValue(row->minV);
    maxBox->setRange(-1e9, 1e9);    maxBox->setDecimals(6);    maxBox->setValue(row->maxV);
    stepBox->setRange(1e-6, 1e6);   stepBox->setDecimals(6);   stepBox->setValue(row->step);
    decBox->setRange(0, 9);         decBox->setValue(row->decimals);

    form->addRow(QStringLiteral("分组"), groupEdit);
    form->addRow(QStringLiteral("名称"), labelEdit);
    form->addRow(QStringLiteral("单位"), unitEdit);
    form->addRow(QStringLiteral("比例(显示=原始×比例+偏移)"), scaleBox);
    form->addRow(QStringLiteral("偏移"), offsetBox);
    form->addRow(QStringLiteral("最小 / 最大(相等表示不限)"), minBox);
    form->addRow(QStringLiteral("最大"), maxBox);
    form->addRow(QStringLiteral("步进"), stepBox);
    form->addRow(QStringLiteral("小数位"), decBox);

    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(bb);
    QObject::connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted) return false;

    if (isNew && varBox) {
        row->path = varBox->currentData().toString();
        if (row->path.isEmpty()) return false;
        if (row->label.isEmpty()) row->label = shortVarName(row->path);
    }
    row->group = groupEdit->text().trimmed().isEmpty() ? QStringLiteral("参数")
                                                       : groupEdit->text().trimmed();
    row->label = labelEdit->text().trimmed().isEmpty() ? shortVarName(row->path)
                                                       : labelEdit->text().trimmed();
    row->unit = unitEdit->text().trimmed();
    row->scale = scaleBox->value();
    row->offset = offsetBox->value();
    row->minV = minBox->value();
    row->maxV = maxBox->value();
    row->step = stepBox->value();
    row->decimals = decBox->value();
    return true;
}

}  // namespace

ParamTableWidget::ParamTableWidget(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->setSpacing(4);

    tree_ = new QTreeWidget(this);
    tree_->setObjectName("paramTree");
    tree_->setColumnCount(4);
    tree_->setHeaderLabels({QStringLiteral("名称"), QStringLiteral("当前值"),
                            QStringLiteral("目标值"), QStringLiteral("单位")});
    tree_->setRootIsDecorated(true);
    tree_->setAlternatingRowColors(true);
    tree_->setUniformRowHeights(true);
    tree_->setEditTriggers(QAbstractItemView::NoEditTriggers);  /* 双列点击才进编辑 */
    tree_->header()->setSectionResizeMode(ColName, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(ColCur, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(ColTarget, QHeaderView::ResizeToContents);
    tree_->header()->setSectionResizeMode(ColUnit, QHeaderView::ResizeToContents);

    auto* del = new ParamSpinDelegate(tree_);
    del->setView(tree_);
    tree_->setItemDelegateForColumn(ColTarget, del);

    lay->addWidget(tree_, 1);

    auto* bar = new QHBoxLayout;
    bar->setSpacing(6);
    auto* writeAll = new QPushButton(QStringLiteral("写入全部"), this);
    writeAll->setToolTip(QStringLiteral("按表中顺序把每行的目标值写入目标"));
    bar->addWidget(writeAll);
    bar->addStretch(1);
    lay->addLayout(bar);

    connect(writeAll, &QPushButton::clicked, this, [this] { emit writeAllRequested(); });
    connect(tree_, &QTreeWidget::itemChanged, this, &ParamTableWidget::onItemChanged);
    connect(tree_, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int col) {
                if (!item || items_.isEmpty()) return;
                const int row = item->data(ColName, Qt::UserRole).toInt();
                if (row < 0 || row >= rows_.size()) return;
                if (col == ColTarget) {
                    tree_->editItem(item, ColTarget);
                }
            });
}

void ParamTableWidget::setMonitorModel(MonitorModel* m) {
    model_ = m;
    rebuild();
}

void ParamTableWidget::rebuild() {
    const QSignalBlocker block(tree_);
    tree_->clear();
    items_.clear();
    if (!model_) return;

    QHash<QString, QTreeWidgetItem*> groups;
    for (int i = 0; i < rows_.size(); ++i) {
        const ParamRow& r = rows_[i];
        QTreeWidgetItem* g = groups.value(r.group);
        if (!g) {
            g = new QTreeWidgetItem(tree_);
            g->setText(0, r.group);
            g->setFirstColumnSpanned(true);
            QFont f = g->font(0);
            f.setBold(true);
            g->setFont(0, f);
            g->setFlags(Qt::ItemIsEnabled);
            groups.insert(r.group, g);
        }
        auto* it = new QTreeWidgetItem(g);
        it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        items_.append(it);
        applyRow(i);
    }
    tree_->expandAll();
}

void ParamTableWidget::applyRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= items_.size()) return;
    ParamRow& r = rows_[rowIdx];
    QTreeWidgetItem* it = items_[rowIdx];
    const QSignalBlocker block(tree_);

    it->setText(ColName, r.label.isEmpty() ? shortVarName(r.path) : r.label);
    it->setText(ColUnit, r.unit);
    it->setData(ColName, Qt::UserRole, rowIdx);
    /* 供 delegate 读取 */
    const bool limited = (r.minV != r.maxV);
    it->setData(ColTarget, Qt::UserRole + 1, limited ? r.minV : -1e12);
    it->setData(ColTarget, Qt::UserRole + 2, limited ? r.maxV : 1e12);
    it->setData(ColTarget, Qt::UserRole + 3, r.decimals);
    it->setData(ColTarget, Qt::UserRole + 4, r.step);

    const int li = model_ ? model_->leafIndexByPath(r.path) : -1;
    if (li >= 0) {
        const double eng = toEng(r, model_->leaf(li).cur);
        it->setText(ColCur, QString::number(eng, 'f', r.decimals));
    } else {
        it->setText(ColCur, QStringLiteral("—"));
    }
    it->setText(ColTarget, QString::number(r.targetEng, 'f', r.decimals));
}

void ParamTableWidget::refresh() {
    if (!model_ || updating_) return;
    updating_ = true;
    for (int i = 0; i < rows_.size() && i < items_.size(); ++i) {
        const ParamRow& r = rows_[i];
        const int li = model_->leafIndexByPath(r.path);
        if (li < 0) continue;
        const double eng = toEng(r, model_->leaf(li).cur);
        const QString txt = QString::number(eng, 'f', r.decimals);
        if (items_[i]->text(ColCur) != txt) items_[i]->setText(ColCur, txt);
    }
    updating_ = false;
}

void ParamTableWidget::onItemChanged(QTreeWidgetItem* item, int column) {
    if (updating_ || !item) return;
    if (column != ColTarget) {
        /* 只有目标值可编辑; 其他列被改了就忽略 */
        return;
    }
    const int row = item->data(ColName, Qt::UserRole).toInt();
    if (row < 0 || row >= rows_.size()) return;
    bool ok = false;
    const double eng = item->text(ColTarget).toDouble(&ok);
    if (!ok) {
        applyRow(row);
        return;
    }
    commitRow(row, eng);
}

void ParamTableWidget::commitRow(int rowIdx, double engValue) {
    ParamRow& r = rows_[rowIdx];
    if (r.minV != r.maxV) {
        engValue = qBound(r.minV, engValue, r.maxV);
    }
    r.targetEng = engValue;
    emit writeRequested(r.path, toRaw(r, engValue));
    /* 目标值显示规范化后的工程值 */
    const QSignalBlocker block(tree_);
    items_[rowIdx]->setText(ColTarget, QString::number(engValue, 'f', r.decimals));
}

QVector<QPair<QString, double>> ParamTableWidget::targetWrites() const {
    QVector<QPair<QString, double>> out;
    out.reserve(rows_.size());
    for (int i = 0; i < rows_.size() && i < items_.size(); ++i) {
        const ParamRow& r = rows_[i];
        bool ok = false;
        double eng = items_[i]->text(ColTarget).toDouble(&ok);
        if (!ok) eng = r.offset;
        if (r.minV != r.maxV) eng = qBound(r.minV, eng, r.maxV);
        out.append({r.path, toRaw(r, eng)});
    }
    return out;
}

bool ParamTableWidget::addParamInteractive(const QString& preselectPath) {
    if (!model_ || model_->leafCount() == 0) return false;
    ParamRow row;
    row.label = shortVarName(preselectPath);
    row.path = preselectPath;
    if (!editParamDialog(this, model_, &row, true)) return false;
    if (row.path.isEmpty()) return false;
    rows_.append(row);
    rebuild();
    return true;
}

void ParamTableWidget::editRow(int rowIdx) {
    if (!model_ || rowIdx < 0 || rowIdx >= rows_.size()) return;
    ParamRow row = rows_[rowIdx];
    if (!editParamDialog(this, model_, &row, false)) return;
    rows_[rowIdx] = row;
    rebuild();
}

void ParamTableWidget::removeRow(int rowIdx) {
    if (rowIdx < 0 || rowIdx >= rows_.size()) return;
    rows_.remove(rowIdx);
    rebuild();
}

void ParamTableWidget::showMenu(const QPoint& globalPos) {
    QMenu menu(this);
    menu.addAction(QStringLiteral("添加参数…"), this, [this] { addParamInteractive(); });
    QTreeWidgetItem* it = tree_->currentItem();
    const int row = (it && !items_.isEmpty()) ? it->data(ColName, Qt::UserRole).toInt() : -1;
    const bool hasRow = row >= 0 && row < rows_.size();
    if (hasRow) {
        menu.addAction(QStringLiteral("编辑参数…"), this, [this, row] { editRow(row); });
        menu.addAction(QStringLiteral("删除参数"), this, [this, row] { removeRow(row); });
    }
    menu.addSeparator();
    menu.addAction(QStringLiteral("写入全部"), this, [this] { emit writeAllRequested(); });
    menu.exec(globalPos);
}

void ParamTableWidget::contextMenuEvent(QContextMenuEvent* e) {
    showMenu(e->globalPos());
    e->accept();
}

void ParamTableWidget::saveState(QSettings& s) const {
    s.beginWriteArray("paramTable/items", rows_.size());
    for (int i = 0; i < rows_.size(); ++i) {
        s.setArrayIndex(i);
        s.setValue("path", rows_[i].path);
        s.setValue("group", rows_[i].group);
        s.setValue("label", rows_[i].label);
        s.setValue("unit", rows_[i].unit);
        s.setValue("scale", rows_[i].scale);
        s.setValue("offset", rows_[i].offset);
        s.setValue("min", rows_[i].minV);
        s.setValue("max", rows_[i].maxV);
        s.setValue("target", rows_[i].targetEng);
        s.setValue("step", rows_[i].step);
        s.setValue("decimals", rows_[i].decimals);
    }
    s.endArray();
}

void ParamTableWidget::restoreState(QSettings& s) {
    rows_.clear();
    const int n = s.beginReadArray("paramTable/items");
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        ParamRow r;
        r.path = s.value("path").toString();
        if (r.path.isEmpty()) continue;
        r.group = s.value("group", QStringLiteral("参数")).toString();
        r.label = s.value("label").toString();
        r.unit = s.value("unit").toString();
        r.scale = s.value("scale", 1.0).toDouble();
        r.offset = s.value("offset", 0.0).toDouble();
        r.minV = s.value("min", 0.0).toDouble();
        r.maxV = s.value("max", 0.0).toDouble();
        r.targetEng = s.value("target", 0.0).toDouble();
        r.step = s.value("step", 0.1).toDouble();
        r.decimals = s.value("decimals", 3).toInt();
        rows_.append(r);
    }
    s.endArray();
    rebuild();
}