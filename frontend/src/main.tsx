import { createRoot } from 'react-dom/client'
import { SetupPage } from './features/setup/SetupPage'
import { createSetupService } from './platform/setup-service'
import { desktopWindow, invokeSetup } from './platform/desktop'

const setupService = createSetupService(invokeSetup)
const root = document.getElementById('root')
if (!root) throw new Error('Missing application root')
createRoot(root).render(<SetupPage service={setupService} host={desktopWindow} />)
