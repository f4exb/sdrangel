///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Vasyl Samoilov                                             //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cmath>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QToolButton>
#include <QVBoxLayout>

#include "audio/audiodeviceinfo.h"
#include "dialplan.h"

#include "cellulardialplan.h"

namespace
{

const char* const kMatchNames[] = {"exact", "prefix", "any", "the console's number", "a phone", "the caller's SMS centre"};
const char* const kCauseNames[] = {"unknown number", "busy", "congestion", "out of order"};

QWidget *row(QWidget *parent, std::initializer_list<QWidget*> widgets)
{
    QWidget *w = new QWidget(parent);
    QHBoxLayout *layout = new QHBoxLayout(w);
    layout->setContentsMargins(0, 0, 0, 0);
    for (QWidget *child : widgets) {
        layout->addWidget(child);
    }
    layout->addStretch(1);
    return w;
}

QLabel *label(QWidget *parent, const QString& text)
{
    return new QLabel(text, parent);
}

// an entry the system does not have: not shown (its index stays, the indexes are the rule's values)
void hideItem(QComboBox *box, int index)
{
    if (QListView *view = qobject_cast<QListView*>(box->view())) {
        view->setRowHidden(index, true);
    }
    if (QStandardItemModel *model = qobject_cast<QStandardItemModel*>(box->model())) {
        model->item(index)->setEnabled(false);
    }
}

} // namespace

// ---- the words ----

QString CellularDialplanText::match(const CellularDialRule& rule)
{
    const int m = std::max(0, std::min(5, rule.m_match));
    if (m == CellularDialRule::MatchExact || m == CellularDialRule::MatchPrefix) {
        return QString("%1 %2").arg(kMatchNames[m]).arg(rule.m_pattern);
    }
    return kMatchNames[m];
}

QString CellularDialplanText::length(const CellularDialRule& rule)
{
    if (rule.m_minLength <= 0 && rule.m_maxLength <= 0) {
        return QString();
    }
    if (rule.m_minLength == rule.m_maxLength) {
        return QString::number(rule.m_minLength);
    }
    if (rule.m_maxLength <= 0) {
        return QString("%1 or more").arg(rule.m_minLength);
    }
    if (rule.m_minLength <= 0) {
        return QString("up to %1").arg(rule.m_maxLength);
    }
    return QString("%1-%2").arg(rule.m_minLength).arg(rule.m_maxLength);
}

static QString rewriteText(int strip, const QString& add, const QString& set)
{
    if (!set.isEmpty()) {
        return "set " + set;
    }
    QStringList parts;
    if (strip > 0) {
        parts.append(QString("strip %1").arg(strip));
    }
    if (!add.isEmpty()) {
        parts.append("add " + add);
    }
    return parts.join(", ");
}

QString CellularDialplanText::dialled(const CellularDialRule& rule)
{
    return rewriteText(rule.m_dialStrip, rule.m_dialAdd, QString());
}

QString CellularDialplanText::caller(const CellularDialRule& rule)
{
    return rewriteText(rule.m_callerStrip, rule.m_callerAdd, rule.m_callerSet);
}

QString CellularDialplanText::target(const CellularDialRule& rule)
{
    const CellularFarEnd& fe = rule.m_farEnd;

    switch (rule.m_target)
    {
    case CellularDialRule::TargetPhone: return "the phone";
    case CellularDialRule::TargetConsole: return "the console";
    case CellularDialRule::TargetSmsCentre: return "the SMS centre";
    case CellularDialRule::TargetSip: return "SIP";
    case CellularDialRule::TargetEcho:
        return QString("echo, %1 s, %2 dB%3").arg(fe.m_echoDelayMs / 1000.0, 0, 'f', 1).arg(fe.m_echoLevelDb)
            .arg(fe.m_echoAnnounce ? ", tone" : "");
    case CellularDialRule::TargetMusic:
    {
        const QString source = fe.m_musicSource == CellularFarEnd::MusicFile ? QString("file %1").arg(fe.m_musicFile.section('/', -1))
            : fe.m_musicSource == CellularFarEnd::MusicInput ? QString("input %1").arg(fe.m_musicInput.isEmpty() ? "default" : fe.m_musicInput)
            : QString("built-in melody");
        return QString("music, %1, %2 dB%3").arg(source).arg(fe.m_musicLevelDb)
            .arg(fe.m_musicLoop || fe.m_musicSource == CellularFarEnd::MusicInput ? "" : ", once");
    }
    default:
        break;
    }
    return QString("refused (%1)").arg(kCauseNames[std::max(0, std::min(3, rule.m_cause))]);
}

QString CellularDialplanText::exampleDialled(const CellularDialRule& rule, bool amps)
{
    const QString phone = amps ? "2162177526" : "3726136";
    QString number;

    switch (rule.m_match)
    {
    case CellularDialRule::MatchExact: number = rule.m_pattern; break;
    case CellularDialRule::MatchPrefix: number = rule.m_pattern + phone; break;
    case CellularDialRule::MatchConsole: number = "1000001"; break;
    default: number = phone; break;
    }
    // as long as the rule asks for
    if (rule.m_maxLength > 0 && number.size() > rule.m_maxLength) {
        number = number.left(rule.m_maxLength);
    }
    while (rule.m_minLength > 0 && number.size() < rule.m_minLength) {
        number += QString::number(number.size() % 10);
    }
    return number;
}

QString CellularDialplanText::exampleCaller(bool amps)
{
    return amps ? "2163334444" : "3111111";
}

QString CellularDialplanText::rewrite(const QString& number, int strip, const QString& add, const QString& set)
{
    if (!set.isEmpty()) {
        return set;
    }
    return add + number.mid(std::max(0, strip));
}

QStringList CellularDialplanText::test(const CellularNetworkSettings& network, const QString& consoleNumber,
    const QString& callerCentre, const QString& caller, const QString& dialled)
{
    static const modemcellular::DialRule::Match matches[] = {modemcellular::DialRule::Match::Exact,
        modemcellular::DialRule::Match::Prefix, modemcellular::DialRule::Match::Any, modemcellular::DialRule::Match::Console,
        modemcellular::DialRule::Match::Phone, modemcellular::DialRule::Match::SmsCentre};
    const bool amps = network.isAmpsFamily();
    const int phoneDigits = amps ? 10 : 7;
    modemcellular::Dialplan::Context context;
    context.console = consoleNumber.toStdString();
    context.isPhone = [phoneDigits](const std::string& number) {
        return static_cast<int>(number.size()) == phoneDigits && number.find_first_not_of("0123456789") == std::string::npos;
    };
    const std::string centre = network.m_smscNumber.toStdString();
    const std::string own = callerCentre.toStdString();
    context.isSmsCentre = [amps, centre, own](const std::string&, const std::string& number) {
        return !amps && !number.empty() && (number == centre || number == own);
    };

    QStringList lines;
    for (int i = 0; i < network.m_dialplan.size(); i++)
    {
        const CellularDialRule& r = network.m_dialplan[i];
        modemcellular::DialRule rule;
        rule.match = matches[std::max(0, std::min(5, r.m_match))];
        rule.pattern = r.m_pattern.toStdString();
        rule.minLength = r.m_minLength;
        rule.maxLength = r.m_maxLength;
        rule.dialStrip = r.m_dialStrip;
        rule.dialAdd = r.m_dialAdd.toStdString();
        rule.callerStrip = r.m_callerStrip;
        rule.callerAdd = r.m_callerAdd.toStdString();
        rule.callerSet = r.m_callerSet.toStdString();
        modemcellular::Dialplan one;
        one.setRules({rule});
        const modemcellular::Dialplan::Result result = one.route(caller.toStdString(), dialled.toStdString(), context);
        const QString what = QString("rule %1 %2%3").arg(i + 1).arg(match(r))
            .arg(length(r).isEmpty() ? QString() : QString(", %1 digits").arg(length(r)));

        if (result.rule == 0)
        {
            lines.append(what + ": no");
            continue;
        }
        lines.append(what + ": yes");
        QString target = CellularDialplanText::target(r);
        if (r.m_target == CellularDialRule::TargetPhone) {
            target = QString("the phone %1 on %2 (paged if not registered)").arg(QString::fromStdString(result.dialled)).arg(network.m_name);
        }
        lines.append(QString("dialled %1, caller %2 -> %3").arg(QString::fromStdString(result.dialled))
            .arg(result.caller.empty() ? QString("(none)") : QString::fromStdString(result.caller)).arg(target));
        return lines;
    }
    lines.append(QString("no rule takes %1: refused (unknown number)").arg(dialled));
    return lines;
}

// ---- the dialog ----

CellularRuleDialog::CellularRuleDialog(const CellularDialRule& rule, bool amps, const QString& title, QWidget *parent) :
    QDialog(parent),
    m_amps(amps)
{
    setWindowTitle(title);
    QVBoxLayout *top = new QVBoxLayout(this);
    QFormLayout *form = new QFormLayout();
    top->addLayout(form);
    const QRegularExpressionValidator *digits = new QRegularExpressionValidator(QRegularExpression("[0-9*#]{0,32}"), this);

    // the match
    m_match = new QComboBox(this);
    m_match->addItems({"Exact number", "Prefix", "Any number", "The console's number", "A phone of this network",
        "The caller's SMS centre"});
    m_match->setToolTip("Which dialled numbers the rule takes. A phone of this network: one registered here, or a "
        "number of the phones' form (NMT 7 digits, AMPS 10), which is paged. The caller's SMS centre (NMT): the "
        "phone's own centre number from the book, else the network's");
    m_pattern = new QLineEdit(this);
    m_pattern->setValidator(digits);
    m_pattern->setPlaceholderText("digits");
    m_pattern->setToolTip("The number (exact) or its first digits (prefix)");
    form->addRow("Match", row(this, {m_match, m_pattern}));
    m_minLength = new QSpinBox(this);
    m_minLength->setRange(0, 32);
    m_minLength->setSpecialValueText("any");
    m_maxLength = new QSpinBox(this);
    m_maxLength->setRange(0, 32);
    m_maxLength->setSpecialValueText("any");
    m_minLength->setToolTip("The fewest digits the dialled number has, any: no limit");
    m_maxLength->setToolTip("The most digits the dialled number has, any: no limit");
    form->addRow("Length", row(this, {label(this, "from"), m_minLength, label(this, "to"), m_maxLength, label(this, "digits")}));

    // the rewrites
    m_dialStrip = new QSpinBox(this);
    m_dialStrip->setRange(0, 32);
    m_dialStrip->setToolTip("So many first digits of the dialled number are taken away");
    m_dialAdd = new QLineEdit(this);
    m_dialAdd->setValidator(digits);
    m_dialAdd->setToolTip("Then these digits are put in front");
    m_dialExample = new QLabel(this);
    form->addRow("Dialled becomes", row(this, {label(this, "strip"), m_dialStrip, label(this, "add"), m_dialAdd}));
    form->addRow("", m_dialExample);
    m_callerStrip = new QSpinBox(this);
    m_callerStrip->setRange(0, 32);
    m_callerStrip->setToolTip("The calling number the called phone is given: so many first digits taken away");
    m_callerAdd = new QLineEdit(this);
    m_callerAdd->setValidator(digits);
    m_callerAdd->setToolTip("Then these digits put in front");
    m_callerSet = new QLineEdit(this);
    m_callerSet->setValidator(digits);
    m_callerSet->setPlaceholderText("unchanged");
    m_callerSet->setToolTip("A number given in place of the caller's (empty: the caller's, stripped and added to)");
    m_callerExample = new QLabel(this);
    form->addRow("Caller becomes", row(this, {label(this, "strip"), m_callerStrip, label(this, "add"), m_callerAdd,
        label(this, "or set"), m_callerSet}));
    form->addRow("", m_callerExample);

    // where it goes
    m_target = new QComboBox(this);
    m_target->addItems({"The phone (on this network)", "The console", "The SMS centre", "Echo", "Music", "Refused", "SIP"});
    m_target->setToolTip("Where the call goes, with the dialled number as rewritten: the phone of that number on this "
        "network (paged if it is not registered), the console, the SMS centre (NMT: a short message call), echo or "
        "music, refused with the tone of a cause, or out by the SIP connection (the SIP button; a call that came by "
        "SIP is not sent back)");
    form->addRow("Goes to", m_target);
    m_cause = new QComboBox(this);
    m_cause->addItems({"Unknown number", "Busy", "Congestion", "Out of order"});
    m_cause->setToolTip("The tone the caller hears before the call ends");
    m_causeRow = row(this, {m_cause});
    form->addRow("Cause", m_causeRow);
    if (m_amps)
    {
        // AMPS, TACS and JTACS have no short messages: no SMS centre to match or to go to
        hideItem(m_match, CellularDialRule::MatchSmsCentre);
        hideItem(m_target, CellularDialRule::TargetSmsCentre);
        m_match->setToolTip("Which dialled numbers the rule takes. A phone of this network: one registered here, or a "
            "number of 10 digits, which is paged");
        m_target->setToolTip("Where the call goes, with the dialled number as rewritten: the phone of that number on "
            "this network (paged if it is not registered), the console, echo or music, refused with the tone of a "
            "cause, or out by the SIP connection (the SIP button; a call that came by SIP is not sent back)");
    }

    // the echo
    m_echoBox = new QWidget(this);
    QFormLayout *echo = new QFormLayout(m_echoBox);
    echo->setContentsMargins(12, 0, 0, 0);
    m_echoDelay = new QDoubleSpinBox(m_echoBox);
    m_echoDelay->setRange(0.2, 3.0);
    m_echoDelay->setSingleStep(0.1);
    m_echoDelay->setDecimals(1);
    m_echoDelay->setSuffix(" s");
    m_echoDelay->setToolTip("How late the caller hears itself: short to hear the radio path, long to hear oneself clearly");
    echo->addRow("Delay", m_echoDelay);
    m_echoLevel = new QSpinBox(m_echoBox);
    m_echoLevel->setRange(-30, 0);
    m_echoLevel->setSuffix(" dB");
    m_echoLevel->setToolTip("The level of the echo, never louder than the caller spoke");
    echo->addRow("Level", m_echoLevel);
    m_echoAnnounce = new QCheckBox("A tone when it answers", m_echoBox);
    m_echoAnnounce->setToolTip("1 kHz for 200 ms when the echo answers, so the caller knows");
    echo->addRow(m_echoAnnounce);
    form->addRow(m_echoBox);

    // the music
    m_musicBox = new QWidget(this);
    QFormLayout *music = new QFormLayout(m_musicBox);
    music->setContentsMargins(12, 0, 0, 0);
    m_musicSource = new QComboBox(m_musicBox);
    m_musicSource->addItems({"Built-in melody", "Sound file (WAV)", "Audio input"});
    music->addRow("Source", m_musicSource);
    m_musicFileRow = new QWidget(m_musicBox);
    QHBoxLayout *fileLayout = new QHBoxLayout(m_musicFileRow);
    fileLayout->setContentsMargins(0, 0, 0, 0);
    m_musicFile = new QLineEdit(m_musicFileRow);
    m_musicFile->setToolTip("A 16 bit PCM WAV file, any rate, mono or stereo");
    QToolButton *browse = new QToolButton(m_musicFileRow);
    browse->setText("...");
    browse->setToolTip("Pick the sound file");
    fileLayout->addWidget(m_musicFile, 1);
    fileLayout->addWidget(browse);
    music->addRow("File", m_musicFileRow);
    m_musicInput = new QComboBox(m_musicBox);
    m_musicInput->addItem("Default", QString());
    for (const AudioDeviceInfo& d : AudioDeviceInfo::availableInputDevices()) {
        m_musicInput->addItem(d.deviceName(), d.deviceName());
    }
    m_musicInput->setToolTip("The SDRangel audio input that plays to the caller");
    music->addRow("Input", m_musicInput);
    m_musicLevel = new QSpinBox(m_musicBox);
    m_musicLevel->setRange(-30, 0);
    m_musicLevel->setSuffix(" dB");
    m_musicLevel->setToolTip("The level of the music, never louder than the source (full scale at the speech reference)");
    music->addRow("Level", m_musicLevel);
    m_musicLoop = new QComboBox(m_musicBox);
    m_musicLoop->addItems({"Looped", "Once, then hang up"});
    music->addRow("Play", m_musicLoop);
    form->addRow(m_musicBox);

    QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    top->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QToolButton::clicked, this, [this]() {
        const QString path = QFileDialog::getOpenFileName(this, "Music for the calls", m_musicFile->text(), "WAV files (*.wav)");
        if (!path.isEmpty()) {
            m_musicFile->setText(path);
        }
    });

    // the rule
    m_match->setCurrentIndex(std::max(0, std::min(5, rule.m_match)));
    m_pattern->setText(rule.m_pattern);
    m_minLength->setValue(rule.m_minLength);
    m_maxLength->setValue(rule.m_maxLength);
    m_dialStrip->setValue(rule.m_dialStrip);
    m_dialAdd->setText(rule.m_dialAdd);
    m_callerStrip->setValue(rule.m_callerStrip);
    m_callerAdd->setText(rule.m_callerAdd);
    m_callerSet->setText(rule.m_callerSet);
    m_target->setCurrentIndex(std::max(0, std::min(static_cast<int>(CellularDialRule::TargetSip), rule.m_target)));
    m_cause->setCurrentIndex(std::max(0, std::min(3, rule.m_cause)));
    const CellularFarEnd& fe = rule.m_farEnd;
    m_echoDelay->setValue(fe.m_echoDelayMs / 1000.0);
    m_echoLevel->setValue(fe.m_echoLevelDb);
    m_echoAnnounce->setChecked(fe.m_echoAnnounce);
    m_musicSource->setCurrentIndex(std::max(0, std::min(2, fe.m_musicSource)));
    m_musicFile->setText(fe.m_musicFile);
    m_musicInput->setCurrentIndex(std::max(0, m_musicInput->findData(fe.m_musicInput)));
    m_musicLevel->setValue(fe.m_musicLevelDb);
    m_musicLoop->setCurrentIndex(fe.m_musicLoop ? 0 : 1);

    for (QComboBox *box : {m_match, m_target, m_musicSource}) {
        connect(box, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &CellularRuleDialog::shown);
    }
    for (QSpinBox *box : {m_minLength, m_maxLength, m_dialStrip, m_callerStrip}) {
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged), this, &CellularRuleDialog::shown);
    }
    for (QLineEdit *edit : {m_pattern, m_dialAdd, m_callerAdd, m_callerSet}) {
        connect(edit, &QLineEdit::textChanged, this, &CellularRuleDialog::shown);
    }
    shown();
}

void CellularRuleDialog::shown()
{
    const CellularDialRule r = rule();
    const bool pattern = r.m_match == CellularDialRule::MatchExact || r.m_match == CellularDialRule::MatchPrefix;
    m_pattern->setVisible(pattern);
    m_causeRow->setEnabled(r.m_target == CellularDialRule::TargetRefuse);
    m_echoBox->setVisible(r.m_target == CellularDialRule::TargetEcho);
    m_musicBox->setVisible(r.m_target == CellularDialRule::TargetMusic);
    m_musicFileRow->setEnabled(r.m_farEnd.m_musicSource == CellularFarEnd::MusicFile);
    m_musicInput->setEnabled(r.m_farEnd.m_musicSource == CellularFarEnd::MusicInput);
    m_musicLoop->setEnabled(r.m_farEnd.m_musicSource != CellularFarEnd::MusicInput);     // a live input plays on
    m_callerStrip->setEnabled(r.m_callerSet.isEmpty());
    m_callerAdd->setEnabled(r.m_callerSet.isEmpty());

    const QString dialled = CellularDialplanText::exampleDialled(r, m_amps);
    const QString caller = CellularDialplanText::exampleCaller(m_amps);
    m_dialExample->setText(QString("e.g. %1 becomes %2").arg(dialled)
        .arg(CellularDialplanText::rewrite(dialled, r.m_dialStrip, r.m_dialAdd)));
    m_callerExample->setText(QString("e.g. %1 becomes %2").arg(caller)
        .arg(CellularDialplanText::rewrite(caller, r.m_callerStrip, r.m_callerAdd, r.m_callerSet)));
    adjustSize();
}

CellularDialRule CellularRuleDialog::rule() const
{
    CellularDialRule r;
    r.m_match = m_match->currentIndex();
    r.m_pattern = m_pattern->text();
    r.m_minLength = m_minLength->value();
    r.m_maxLength = m_maxLength->value();
    r.m_dialStrip = m_dialStrip->value();
    r.m_dialAdd = m_dialAdd->text();
    r.m_callerStrip = m_callerStrip->value();
    r.m_callerAdd = m_callerAdd->text();
    r.m_callerSet = m_callerSet->text();
    r.m_target = m_target->currentIndex();
    r.m_cause = m_cause->currentIndex();
    CellularFarEnd& fe = r.m_farEnd;
    fe.m_echoDelayMs = static_cast<int>(std::lround(m_echoDelay->value() * 1000.0));
    fe.m_echoLevelDb = m_echoLevel->value();
    fe.m_echoAnnounce = m_echoAnnounce->isChecked();
    fe.m_musicSource = m_musicSource->currentIndex();
    fe.m_musicFile = m_musicFile->text();
    fe.m_musicInput = m_musicInput->currentData().toString();
    fe.m_musicLevelDb = m_musicLevel->value();
    fe.m_musicLoop = m_musicLoop->currentIndex() == 0;
    return r;
}
