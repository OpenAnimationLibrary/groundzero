// Windows containment of helper processes (contract w7-helper-sandbox
// section 4): an AppContainer the process is created in, on top of the kill-on-
// close job the worker owns. Written without a Windows machine: first proven at
// the W8 Release CI.
#ifdef _WIN32

#include "automation_sandbox.h"

#include "automation_helper_launch.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QProcess>
#include <QVector>

#include <qt_windows.h>

#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>

#include <atomic>
#include <mutex>
#include <string>

namespace GroundzeroAutomation {
namespace {

constexpr DWORD ReadAccess  = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
constexpr DWORD StageAccess = FILE_GENERIC_READ | FILE_GENERIC_WRITE |
                              FILE_GENERIC_EXECUTE | DELETE | FILE_DELETE_CHILD;

struct Grant final {
  QString path;
  DWORD access = 0;
  // True for a directory whose files take the entry too.
  bool inherit = false;
};

[[noreturn]] void refuseContainer(const QString& kind, const char* step,
                                  long code) {
  throw Error("unsupported_containment",
              "A helper cannot be contained on this system: its AppContainer "
              "could not be set up.",
              {{"kind", kind},
               {"reason", QString::fromLatin1(step)},
               {"windows_error", QString::number(code)}});
}

// Add (grant) or remove (revoke) the container's entry in a path's DACL.
bool changeEntry(const Grant& grant, PSID sid, ACCESS_MODE mode) {
  PACL current              = nullptr;
  PSECURITY_DESCRIPTOR hold = nullptr;
  const std::wstring path   = grant.path.toStdWString();
  if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                            DACL_SECURITY_INFORMATION, nullptr, nullptr,
                            &current, nullptr, &hold) != ERROR_SUCCESS)
    return false;
  EXPLICIT_ACCESS_W entry{};
  entry.grfAccessPermissions = grant.access;
  entry.grfAccessMode        = mode;
  entry.grfInheritance =
      grant.inherit ? SUB_CONTAINERS_AND_OBJECTS_INHERIT : NO_INHERITANCE;
  entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  entry.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
  entry.Trustee.ptstrName   = static_cast<LPWSTR>(sid);
  PACL updated              = nullptr;
  bool changed              = SetEntriesInAclW(1, &entry, current, &updated) ==
                 ERROR_SUCCESS;
  if (changed)
    changed = SetNamedSecurityInfoW(const_cast<LPWSTR>(path.c_str()),
                                    SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                    nullptr, nullptr, updated,
                                    nullptr) == ERROR_SUCCESS;
  if (updated) LocalFree(updated);
  LocalFree(hold);
  return changed;
}

// One container for one start. It is a child of the QProcess, so it ends with
// the process object: the entries it added are removed and the profile is
// deleted.
class Container final : public QObject {
public:
  Container(QProcess* process, const QString& kind,
            const QVector<Grant>& grants)
      : QObject(process), m_kind(kind) {
    setObjectName(ObjectName);
    static std::atomic<int> counter{0};
    m_name = QString("GroundzeroHelper.%1.%2")
                 .arg(QCoreApplication::applicationPid())
                 .arg(counter.fetch_add(1));
    const std::wstring name = m_name.toStdWString();
    HRESULT created         = CreateAppContainerProfile(
        name.c_str(), name.c_str(), name.c_str(), nullptr, 0, &m_sid);
    // A worker that was killed left its profile behind, and process ids are
    // reused: a profile of this name belongs to no running worker.
    if (created == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
      DeleteAppContainerProfile(name.c_str());
      created = CreateAppContainerProfile(name.c_str(), name.c_str(),
                                          name.c_str(), nullptr, 0, &m_sid);
    }
    if (FAILED(created)) refuseContainer(kind, "create_profile", created);
    try {
      for (const Grant& grant : grants) {
        if (!changeEntry(grant, m_sid, GRANT_ACCESS))
          refuseContainer(kind, "grant_access", long(GetLastError()));
        m_granted.append(grant);
      }
      prepareAttributes();
    } catch (...) {
      release();
      throw;
    }
  }

  ~Container() override { release(); }

  static constexpr char ObjectName[] = "groundzero_container";

  // Called by QProcess just before CreateProcess: swap its STARTUPINFO for
  // one that carries the container.
  void apply(QProcess::CreateProcessArguments* arguments) {
    m_startup                  = {};
    m_startup.StartupInfo      = *arguments->startupInfo;
    m_startup.StartupInfo.cb   = sizeof(STARTUPINFOEXW);
    m_startup.lpAttributeList  = m_attributes;
    arguments->flags |= EXTENDED_STARTUPINFO_PRESENT;
    arguments->startupInfo = reinterpret_cast<STARTUPINFO*>(&m_startup);
  }

private:
  // Remove the entries this start added, then the profile.
  void release() {
    for (const Grant& grant : m_granted)
      changeEntry(grant, m_sid, REVOKE_ACCESS);
    m_granted.clear();
    if (m_attributes) DeleteProcThreadAttributeList(m_attributes);
    m_attributes = nullptr;
    if (m_sid) FreeSid(m_sid);
    m_sid                   = nullptr;
    const std::wstring name = m_name.toStdWString();
    DeleteAppContainerProfile(name.c_str());
  }

  void prepareAttributes() {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    m_attributeBytes.resize(int(size));
    m_attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(
        m_attributeBytes.data());
    if (!InitializeProcThreadAttributeList(m_attributes, 1, 0, &size)) {
      m_attributes = nullptr;
      refuseContainer(m_kind, "attribute_list", long(GetLastError()));
    }
    m_capabilities                = {};
    m_capabilities.AppContainerSid = m_sid;
    if (!UpdateProcThreadAttribute(m_attributes, 0,
                                   PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                                   &m_capabilities, sizeof(m_capabilities),
                                   nullptr, nullptr))
      refuseContainer(m_kind, "capabilities", long(GetLastError()));
  }

  QString m_kind;
  QString m_name;
  PSID m_sid = nullptr;
  QVector<Grant> m_granted;
  QByteArray m_attributeBytes;
  LPPROC_THREAD_ATTRIBUTE_LIST m_attributes = nullptr;
  SECURITY_CAPABILITIES m_capabilities{};
  STARTUPINFOEXW m_startup{};
};

QString canonical(const QString& path, const QString& kind, const char* role) {
  const QString resolved = QFileInfo(path).canonicalFilePath();
  if (resolved.isEmpty())
    throw Error("internal_error",
                "A path the helper's container needs does not exist.",
                {{"reason", "sandbox_profile"},
                 {"kind", kind},
                 {"role", QString::fromLatin1(role)}});
  return QDir::toNativeSeparators(resolved);
}

// Whether a path's DACL already gives the trustee the access of the grant.
bool entryPresent(const Grant& grant, PSID sid) {
  PACL current              = nullptr;
  PSECURITY_DESCRIPTOR hold = nullptr;
  const std::wstring path   = grant.path.toStdWString();
  if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT,
                            DACL_SECURITY_INFORMATION, nullptr, nullptr,
                            &current, nullptr, &hold) != ERROR_SUCCESS)
    return false;
  TRUSTEE_W trustee{};
  BuildTrusteeWithSidW(&trustee, sid);
  ACCESS_MASK rights = 0;
  const bool known =
      GetEffectiveRightsFromAclW(current, &trustee, &rights) == ERROR_SUCCESS;
  LocalFree(hold);
  return known && (rights & grant.access) == grant.access;
}

// A helper is the application itself, started inside the container, so the
// container must read the application folder. An installed application's
// folder already lets ALL APPLICATION PACKAGES read it; an unpacked archive
// or a build tree is given that same entry, once per worker. A folder this
// user may not change is left alone, and the start reports its own failure.
void admitApplicationFolder() {
  static std::once_flag once;
  std::call_once(once, [] {
    PSID packages = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-15-2-1", &packages)) return;
    const Grant folder{
        QDir::toNativeSeparators(QCoreApplication::applicationDirPath()),
        ReadAccess, true};
    if (!entryPresent(folder, packages))
      changeEntry(folder, packages, GRANT_ACCESS);
    LocalFree(packages);
  });
}

// What the container's own SID is given, for this start only.
QVector<Grant> grantsFor(const HelperPolicy& policy,
                         const HelperLaunch& launch) {
  QVector<Grant> grants;
  for (const QString& category : policy.reads) {
    if (category == "staging") {
      grants.append({canonical(launch.stagingDirectory, policy.kind, "staging"),
                     StageAccess, true});
    } else if (category == "media_tools" || category == "lipsync_tools") {
      grants.append(
          {canonical(QFileInfo(launch.program).absolutePath(), policy.kind,
                     "tools"),
           ReadAccess, true});
    } else if (category == "named_files") {
      for (const QString& path : launch.readPaths)
        grants.append(
            {canonical(path, policy.kind, "named_file"), ReadAccess, false});
    } else if (category == "named_directories") {
      for (const QString& path : launch.readDirectories)
        grants.append({canonical(path, policy.kind, "named_directory"),
                       ReadAccess, true});
    }
  }
  // A folder it may write it may also read (StageAccess includes both).
  for (const QString& path : launch.writeDirectories)
    grants.append(
        {canonical(path, policy.kind, "write_directory"), StageAccess, true});
  return grants;
}

// A kind that reads the worker's input roots would need its SID granted on
// whole user trees; it stays under the job alone and is listed as excluded.
bool containable(const HelperPolicy& policy) {
  return !policy.reads.contains("input_roots");
}

}  // namespace

bool containsOnWindows(const HelperPolicy& policy) {
  return containable(policy);
}

void containHelperProcess(QProcess& process, const HelperPolicy& policy,
                          const HelperLaunch& launch) {
  if (!containable(policy)) return;
  while (QObject* old = process.findChild<QObject*>(
             Container::ObjectName, Qt::FindDirectChildrenOnly))
    delete old;
  admitApplicationFolder();
  auto* container =
      new Container(&process, policy.kind, grantsFor(policy, launch));
  process.setCreateProcessArgumentsModifier(
      [container](QProcess::CreateProcessArguments* arguments) {
        container->apply(arguments);
      });
}

}  // namespace GroundzeroAutomation

#endif  // _WIN32
